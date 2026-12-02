#include "backend/peephole.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "backend/machine_cfg.h"

namespace krc::backend {

namespace {

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

bool is_identity(std::string_view line) {
    line = trim(line);
    if (line.rfind("MOV ", 0) == 0) {
        const auto comma = line.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        auto destination = trim(line.substr(4, comma - 4));
        auto source = trim(line.substr(comma + 1));
        return destination == source;
    }
    for (const auto mnemonic : {"ADD ", "MUL "}) {
        if (line.rfind(mnemonic, 0) != 0) {
            continue;
        }
        const auto first = line.find(',');
        const auto second = first == std::string_view::npos ? std::string_view::npos
                                                            : line.find(',', first + 1);
        if (first == std::string_view::npos || second == std::string_view::npos) {
            return false;
        }
        const auto destination = trim(line.substr(std::string_view(mnemonic).size(),
                                                   first - std::string_view(mnemonic).size()));
        const auto source = trim(line.substr(first + 1, second - first - 1));
        auto immediate = trim(line.substr(second + 1));
        if (mnemonic == std::string_view("ADD ")) {
            return destination == source && (immediate == "#0" || immediate == "#0x0");
        }
        if (mnemonic == std::string_view("MUL ")) {
            return destination == source && immediate == "#1";
        }
    }
    return false;
}

// A label line: an identifier or `.L` name followed by a colon. A comment can
// mention a colon, so comments are excluded first.
bool is_label(std::string_view line) {
    line = trim(line);
    return !line.empty() && line.front() != ';' && line.back() == ':';
}

bool is_comment(std::string_view line) {
    line = trim(line);
    return !line.empty() && line.front() == ';';
}

// The target of an unconditional branch, or empty when the line is not one.
std::string_view branch_target(std::string_view line) {
    line = trim(line);
    if (line.empty() || line.front() == ';' || line.back() == ':') {
        return {};
    }
    const auto space = line.find_first_of(" \t");
    if (space == std::string_view::npos) {
        return {};
    }
    const auto mnemonic = line.substr(0, space);
    if (mnemonic != "JMP" && mnemonic != "BRA") {
        return {};
    }
    const auto target = trim(line.substr(space + 1));
    // A register target names no label and is always kept.
    if (target.empty() || target.front() == 'R' || target.front() == '[') {
        return {};
    }
    return target;
}

// The label text without its trailing colon.
std::string_view label_name(std::string_view line) {
    auto name = trim(line);
    name.remove_suffix(1);
    return trim(name);
}

}  // namespace

std::string peephole(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::string result;
    while (std::getline(input, line)) {
        if (is_identity(line)) {
            continue;
        }
        result += line;
        result += '\n';
    }
    return result;
}

std::string forward_store_loads(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto parse = [](std::string_view text, std::string_view mnemonic,
                          std::string& reg, std::string& offset) {
        text = trim(text);
        if (text.rfind(mnemonic, 0) != 0) {
            return false;
        }
        text.remove_prefix(mnemonic.size());
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        reg = std::string(trim(text.substr(0, comma)));
        auto address = trim(text.substr(comma + 1));
        if (address.size() < 8 || address.front() != '[' ||
            address.back() != ']') {
            return false;
        }
        address.remove_prefix(1);
        address.remove_suffix(1);
        const auto plus = address.find('+');
        if (plus == std::string_view::npos) {
            return false;
        }
        if (trim(address.substr(0, plus)) != "R7") {
            return false;
        }
        offset = std::string(trim(address.substr(plus + 1)));
        return !reg.empty() && !offset.empty();
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        std::string reg;
        std::string offset;
        if (!parse(lines[index], "STORE ", reg, offset)) {
            continue;
        }
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto text = trim(lines[next]);
            if (text.empty() || is_comment(text)) {
                ++next;
                continue;
            }
            if (is_label(text)) {
                const auto name = label_name(text);
                // `.L<function>.entry` marks the IR entry block, which has no
                // predecessors, so control reaches it only by falling through
                // the prologue. A store there can be forwarded across it.
                const bool entry_label =
                    name.size() > 6 &&
                    name.compare(name.size() - 6, 6, ".entry") == 0;
                if (name.rfind(".Ldbg.", 0) == 0 || entry_label) {
                    ++next;
                    continue;
                }
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        std::string load_reg;
        std::string load_offset;
        if (parse(lines[next], "LOAD ", load_reg, load_offset) &&
            load_offset == offset) {
            if (load_reg == reg) {
                dead[next] = true;
            } else {
                replacements[next] = "        MOV " + load_reg + ", " + reg;
            }
        }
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

std::string remove_dead_moves(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    const auto mention_count = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto comma = move.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string source;
        if (!register_name(move.substr(4, comma - 4), destination) ||
            !register_name(move.substr(comma + 1), source)) {
            continue;
        }
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++next;
                continue;
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        const auto operation = trim(lines[next]);
        const auto space = operation.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = operation.substr(0, space);
        const bool writes =
            mnemonic == "MOV" || mnemonic == "LOAD" ||
            mnemonic == "LOAD8U" || mnemonic == "LOAD8S" ||
            mnemonic == "LOAD16U" || mnemonic == "LOAD16S" ||
            mnemonic == "LEA" || mnemonic == "ADD" || mnemonic == "SUB" ||
            mnemonic == "MUL" || mnemonic == "DIVS" || mnemonic == "DIVU" ||
            mnemonic == "MODS" || mnemonic == "MODU" || mnemonic == "AND" ||
            mnemonic == "OR" || mnemonic == "XOR" || mnemonic == "SHL" ||
            mnemonic == "SHR" || mnemonic == "SAR" || mnemonic == "NEG" ||
            mnemonic == "NOT" || mnemonic == "POP";
        if (!writes || mention_count(operation, destination) != 1) {
            continue;
        }
        const auto operation_comma = operation.find(',');
        const auto first_operand = trim(operation.substr(
            mnemonic.size(), operation_comma == std::string_view::npos
                                  ? std::string_view::npos
                                  : operation_comma - mnemonic.size()));
        std::string written;
        if (register_name(first_operand, written) && written == destination) {
            dead[index] = true;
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

std::string coalesce_argument_producers(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto parse_register = [](std::string_view text, std::string& reg,
                                   unsigned& number) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        unsigned value = 0;
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(text[index] - '0');
        }
        reg = std::string(text);
        number = value;
        return true;
    };
    const auto mentions = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };

    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto comma = move.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string source;
        unsigned destination_number = 0;
        unsigned source_number = 0;
        if (!parse_register(move.substr(4, comma - 4), destination,
                            destination_number) ||
            !parse_register(move.substr(comma + 1), source, source_number)) {
            continue;
        }
        if (destination_number > 3 || source_number < 12 ||
            source_number > 15 || source == destination) {
            continue;
        }
        std::size_t producer_index = index;
        bool found_producer = false;
        std::string_view mnemonic;
        std::string_view producer;
        std::size_t producer_comma = std::string_view::npos;
        while (producer_index > 0) {
            --producer_index;
            const auto candidate = trim(lines[producer_index]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (candidate.back() == ':') {
                break;
            }
            const auto space = candidate.find_first_of(" \t");
            if (space == std::string_view::npos) {
                continue;
            }
            const auto candidate_mnemonic = candidate.substr(0, space);
            if (candidate_mnemonic == "CALL" || candidate_mnemonic == "RET" ||
                candidate_mnemonic == "HALT" || candidate_mnemonic == "JMP" ||
                candidate_mnemonic == "BRA" ||
                (candidate_mnemonic.size() > 1 &&
                 candidate_mnemonic[0] == 'B')) {
                break;
            }
            const auto candidate_comma = candidate.find(',');
            if (candidate_comma == std::string_view::npos) {
                if (mentions(candidate, source) != 0) {
                    break;
                }
                continue;
            }
            std::string first;
            unsigned first_number = 0;
            if (!parse_register(
                    candidate.substr(space, candidate_comma - space), first,
                    first_number)) {
                if (mentions(candidate, source) != 0) {
                    break;
                }
                continue;
            }
            if (mentions(candidate, destination) != 0) {
                break;
            }
            if (first == source) {
                const bool pure_destination =
                    candidate_mnemonic == "MOV" ||
                    candidate_mnemonic == "LEA" ||
                    candidate_mnemonic == "LOAD" ||
                    candidate_mnemonic == "LOAD8U" ||
                    candidate_mnemonic == "LOAD8S" ||
                    candidate_mnemonic == "LOAD16U" ||
                    candidate_mnemonic == "LOAD16S";
                if (pure_destination && mentions(candidate, source) == 1) {
                    found_producer = true;
                    mnemonic = candidate_mnemonic;
                    producer = candidate;
                    producer_comma = candidate_comma;
                }
                break;
            }
            if (mentions(candidate, source) != 0) {
                break;
            }
        }
        if (!found_producer) {
            continue;
        }
        std::string produced;
        unsigned produced_number = 0;
        if (!parse_register(producer.substr(
                                producer.find_first_of(" \t"),
                                producer_comma - producer.find_first_of(" \t")),
                            produced, produced_number) ||
            produced != source) {
            continue;
        }
        bool source_live = false;
        for (auto after = next_instruction(index + 1); after < lines.size();
             after = next_instruction(after + 1)) {
            const auto candidate = trim(lines[after]);
            if (candidate.back() == ':') {
                source_live = true;
                break;
            }
            const auto candidate_space = candidate.find_first_of(" \t");
            const auto candidate_mnemonic =
                candidate_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, candidate_space);
            if (candidate_mnemonic == "CALL" || candidate_mnemonic == "RET" ||
                candidate_mnemonic == "HALT") {
                break;
            }
            if (candidate_mnemonic == "JMP" || candidate_mnemonic == "BRA" ||
                (candidate_mnemonic.size() > 1 &&
                 candidate_mnemonic[0] == 'B')) {
                source_live = true;
                break;
            }
            if (mentions(candidate, source) == 0) {
                continue;
            }
            const auto candidate_comma = candidate.find(',');
            const auto first = trim(candidate.substr(
                candidate_mnemonic.size(),
                candidate_comma == std::string_view::npos
                    ? std::string_view::npos
                    : candidate_comma - candidate_mnemonic.size()));
            source_live = first != source || mentions(candidate, source) != 1 ||
                          (candidate_mnemonic != "MOV" &&
                           candidate_mnemonic != "LOAD" &&
                           candidate_mnemonic != "LOAD8U" &&
                           candidate_mnemonic != "LOAD8S" &&
                           candidate_mnemonic != "LOAD16U" &&
                           candidate_mnemonic != "LOAD16S" &&
                           candidate_mnemonic != "LEA");
            break;
        }
        if (source_live) {
            continue;
        }
        const auto rest = std::string(trim(producer.substr(
            producer_comma + 1)));
        replacements[producer_index] =
            "        " + std::string(mnemonic) + " " + destination + ", " + rest;
        dead[index] = true;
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

std::string coalesce_load_moves(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    const auto mention_count = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto load = trim(lines[index]);
        const auto space = load.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = load.substr(0, space);
        const bool is_load = mnemonic == "LOAD" || mnemonic == "LOAD8U" ||
                             mnemonic == "LOAD8S" || mnemonic == "LOAD16U" ||
                             mnemonic == "LOAD16S";
        const bool is_lea = mnemonic == "LEA";
        const bool is_alu =
            mnemonic == "ADD" || mnemonic == "SUB" || mnemonic == "MUL" ||
            mnemonic == "DIVS" || mnemonic == "DIVU" || mnemonic == "MODS" ||
            mnemonic == "MODU" || mnemonic == "AND" || mnemonic == "OR" ||
            mnemonic == "XOR" || mnemonic == "SHL" || mnemonic == "SHR" ||
            mnemonic == "SAR" || mnemonic == "NEG" || mnemonic == "NOT";
        if (!is_load && !is_lea && !is_alu) {
            continue;
        }
        const auto comma = load.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        if (!register_name(load.substr(space, comma - space), destination)) {
            continue;
        }
        const auto address = std::string(trim(load.substr(comma + 1)));
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++next;
                continue;
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        const auto move = trim(lines[next]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        std::string move_destination;
        std::string move_source;
        if (!register_name(move.substr(4, move_comma - 4), move_destination) ||
            !register_name(move.substr(move_comma + 1), move_source) ||
            move_source != destination) {
            continue;
        }
        if (move_destination == destination) {
            dead[next] = true;
            continue;
        }
        bool safe = false;
        for (std::size_t after = next + 1; after < lines.size(); ++after) {
            const auto candidate = trim(lines[after]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                break;
            }
            const auto candidate_space = candidate.find_first_of(" \t");
            const auto candidate_mnemonic =
                candidate_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, candidate_space);
            if (candidate_mnemonic == "RET" || candidate_mnemonic == "HALT") {
                safe = destination != "R0";
                break;
            }
            if (candidate_mnemonic == "CALL" || candidate_mnemonic == "BRA" ||
                (candidate_mnemonic.size() > 1 &&
                 candidate_mnemonic.front() == 'J')) {
                break;
            }
            const auto count = mention_count(candidate, destination);
            if (count == 0) {
                continue;
            }
            if (count != 1) {
                break;
            }
            const bool writes =
                candidate_mnemonic == "MOV" || candidate_mnemonic == "LOAD" ||
                candidate_mnemonic == "LOAD8U" || candidate_mnemonic == "LOAD8S" ||
                candidate_mnemonic == "LOAD16U" ||
                candidate_mnemonic == "LOAD16S" || candidate_mnemonic == "LEA" ||
                candidate_mnemonic == "ADD" || candidate_mnemonic == "SUB" ||
                candidate_mnemonic == "MUL" || candidate_mnemonic == "AND" ||
                candidate_mnemonic == "OR" || candidate_mnemonic == "XOR" ||
                candidate_mnemonic == "SHL" || candidate_mnemonic == "SHR" ||
                candidate_mnemonic == "SAR" || candidate_mnemonic == "NEG" ||
                candidate_mnemonic == "NOT" || candidate_mnemonic == "POP";
            if (!writes) {
                break;
            }
            const auto first_comma = candidate.find(',');
            const auto first_operand = trim(candidate.substr(
                candidate_mnemonic.size(),
                first_comma == std::string_view::npos
                    ? std::string_view::npos
                    : first_comma - candidate_mnemonic.size()));
            std::string written;
            safe = register_name(first_operand, written) &&
                   written == destination;
            break;
        }
        if (!safe) {
            continue;
        }
        replacements[index] = "        " + std::string(mnemonic) + " " +
                              move_destination + ", " + address;
        dead[next] = true;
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

// Register numbers and data flow of one emitted KR32 line, shared by the text
// passes that need the CFG: `machine::build_control_flow` takes the analyzer, so
// the same reading of a line has to serve both the pass that removes a dead move
// and the size pass that coalesces a producer into one.
namespace {

int kr32_register_number(std::string_view text) {
    text = trim(text);
    if (text.size() < 2 || text.front() != 'R') {
        return -1;
    }
    int value = 0;
    for (std::size_t index = 1; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return -1;
        }
        value = value * 10 + (text[index] - '0');
    }
    return value < 16 ? value : -1;
}

std::vector<int> kr32_registers_in(std::string_view text) {
    std::vector<int> regs;
    for (std::size_t at = 0; at + 1 < text.size(); ++at) {
        if (text[at] != 'R' ||
            (at > 0 && text[at - 1] >= 'A' && text[at - 1] <= 'Z')) {
            continue;
        }
        std::size_t end = at + 1;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
            ++end;
        }
        if (end == at + 1) {
            continue;
        }
        const auto number =
            kr32_register_number(text.substr(at, end - at));
        if (number >= 0) {
            regs.push_back(number);
        }
        at = end - 1;
    }
    return regs;
}

// `precise` adds the one fact the prologue/epilogue needs: a stack adjustment
// takes an immediate and reads no register. Without it every block that ends in
// an epilogue looks as if it reads all sixteen registers, which is conservative
// enough for the dead-move pass it was written for but hides every value in the
// block before it. The size pass opts in; the existing pass keeps its historical
// reading so its output does not change.
machine::InstructionFlow kr32_instruction_flow(std::string_view raw, bool precise) {
    machine::InstructionFlow flow;
    const auto text = trim(raw);
    const auto space = text.find_first_of(" \t");
    const auto mnemonic =
        space == std::string_view::npos ? text : text.substr(0, space);
    const auto comma = text.find(',');
    const auto first = space == std::string_view::npos
                           ? std::string_view{}
                           : trim(text.substr(
                                 mnemonic.size(),
                                 comma == std::string_view::npos
                                     ? std::string_view::npos
                                     : comma - mnemonic.size()));
    const auto rest = comma == std::string_view::npos
                          ? std::string_view{}
                          : text.substr(comma + 1);
    if (precise && (mnemonic == "ADJSP" || mnemonic == "NOP")) {
        return flow;
    }
    if (mnemonic == "MOV") {
        const int destination = kr32_register_number(first);
        if (destination >= 0) {
            flow.defs.push_back(destination);
        }
        for (const auto reg : kr32_registers_in(rest)) {
            flow.uses.push_back(reg);
        }
        return flow;
    }
    if (mnemonic.rfind("LOAD", 0) == 0 || mnemonic == "LEA") {
        const int destination = kr32_register_number(first);
        if (destination >= 0) {
            flow.defs.push_back(destination);
        }
        for (const auto reg : kr32_registers_in(rest)) {
            flow.uses.push_back(reg);
        }
        return flow;
    }
    if (mnemonic.rfind("STORE", 0) == 0) {
        for (const auto reg : kr32_registers_in(text)) {
            flow.uses.push_back(reg);
        }
        return flow;
    }
    if (mnemonic == "CALL") {
        // R0-R3 carry scalar arguments; R4 carries the hidden aggregate-return
        // destination, and an indirect call reads its target from R5
        // (docs/abi.md, KR32).
        for (int reg = 0; reg <= 5; ++reg) {
            flow.uses.push_back(reg);
        }
        for (int reg = 0; reg <= 6; ++reg) {
            flow.defs.push_back(reg);
        }
        for (int reg = 12; reg <= 15; ++reg) {
            flow.defs.push_back(reg);
        }
        return flow;
    }
    if (mnemonic == "RET") {
        flow.uses = {0, 1};
        flow.falls_through = false;
        return flow;
    }
    if (mnemonic == "HALT") {
        flow.uses = {0};
        flow.falls_through = false;
        return flow;
    }
    if (mnemonic == "JMP" || mnemonic == "BRA" ||
        (mnemonic.size() > 1 && mnemonic.front() == 'J')) {
        if (space != std::string_view::npos) {
            flow.targets.emplace_back(trim(text.substr(space)));
        }
        flow.falls_through = mnemonic != "JMP" && mnemonic != "BRA";
        return flow;
    }
    if (mnemonic == "CMP" || mnemonic.rfind("PUSH", 0) == 0) {
        for (const auto reg : kr32_registers_in(text)) {
            flow.uses.push_back(reg);
        }
        return flow;
    }
    if (mnemonic.rfind("POP", 0) == 0) {
        const int destination = kr32_register_number(first);
        if (destination >= 0) {
            flow.defs.push_back(destination);
        }
        return flow;
    }
    const bool arithmetic =
        mnemonic == "ADD" || mnemonic == "SUB" || mnemonic == "MUL" ||
        mnemonic == "DIVS" || mnemonic == "DIVU" || mnemonic == "MODS" ||
        mnemonic == "MODU" || mnemonic == "AND" || mnemonic == "OR" ||
        mnemonic == "XOR" || mnemonic == "SHL" || mnemonic == "SHR" ||
        mnemonic == "SAR" || mnemonic == "NEG" || mnemonic == "NOT";
    if (arithmetic) {
        const int destination = kr32_register_number(first);
        if (destination >= 0) {
            flow.defs.push_back(destination);
        }
        for (const auto reg : kr32_registers_in(text)) {
            flow.uses.push_back(reg);
        }
        return flow;
    }
    // Unknown instruction: every register may be read.
    for (int reg = 0; reg <= 15; ++reg) {
        flow.uses.push_back(reg);
    }
    return flow;
}

}  // namespace

std::string remove_dead_moves_across_blocks(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto analyze = [](std::string_view raw) {
        return kr32_instruction_flow(raw, false);
    };
    auto flow = machine::build_control_flow(lines, analyze);
    machine::compute_liveness(flow);
    std::vector<bool> dead(lines.size(), false);
    for (const auto& block : flow.blocks) {
        std::set<int> live(block.live_out.begin(), block.live_out.end());
        for (auto position = block.instructions.size(); position-- > 0;) {
            const auto index = block.instructions[position];
            const auto text = trim(lines[index]);
            const auto effects = analyze(text);
            if (text.rfind("MOV ", 0) == 0) {
                const auto comma = text.find(',');
                const int destination =
                    comma == std::string_view::npos
                        ? -1
                        : kr32_register_number(
                              text.substr(4, comma - 4));
                if (destination >= 0 && destination != 7 &&
                    live.find(destination) == live.end()) {
                    dead[index] = true;
                    continue;
                }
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

std::string coalesce_producer_moves(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto analyze = [](std::string_view raw) {
        return kr32_instruction_flow(raw, true);
    };
    auto flow = machine::build_control_flow(lines, analyze);
    machine::compute_liveness(flow);

    // Operand text without the trailing comment, so a comment that names a
    // register cannot make the pass reach a wrong conclusion. Control flow and
    // the intervening-instruction checks use the whole line, where a mention is
    // a reason to stop rather than a fact to read.
    const auto code_of = [](std::string_view text) {
        const auto semicolon = text.find(';');
        return semicolon == std::string_view::npos ? text : text.substr(0, semicolon);
    };
    const auto mnemonic_of = [](std::string_view text) {
        text = trim(text);
        const auto space = text.find_first_of(" \t");
        return space == std::string_view::npos ? text : text.substr(0, space);
    };
    const auto first_operand_of = [](std::string_view text) {
        text = trim(text);
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            return std::string_view{};
        }
        auto rest = trim(text.substr(space));
        const auto comma = rest.find(',');
        return trim(rest.substr(0, comma));
    };
    const auto mentions = [](std::string_view text, std::string_view reg) {
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                return true;
            }
        }
        return false;
    };
    const auto is_control_flow = [](std::string_view mnemonic) {
        return mnemonic == "CALL" || mnemonic == "RET" || mnemonic == "HALT" ||
               mnemonic == "JMP" || mnemonic == "BRA" ||
               (mnemonic.size() > 1 &&
                (mnemonic.front() == 'J' || mnemonic.front() == 'B'));
    };
    // The KR32 three-operand integer operations, i.e. the ones whose destination
    // is not also read in place. `CMP`, `PUSH`, `POP`, `LOAD`, `LEA`, `MOV` are
    // handled (or not attempted) by other passes.
    const auto is_alu_producer = [](std::string_view mnemonic) {
        return mnemonic == "ADD" || mnemonic == "SUB" || mnemonic == "MUL" ||
               mnemonic == "DIV" || mnemonic == "DIVS" || mnemonic == "MOD" ||
               mnemonic == "MODS" || mnemonic == "AND" || mnemonic == "OR" ||
               mnemonic == "XOR" || mnemonic == "SHL" || mnemonic == "SHR" ||
               mnemonic == "SAR" || mnemonic == "MULH" || mnemonic == "MULHU";
    };

    // The register liveness after each instruction line, from the same fixed
    // point the dead-move pass uses.
    std::vector<std::set<int>> live_after(lines.size());
    for (const auto& block : flow.blocks) {
        std::set<int> live(block.live_out.begin(), block.live_out.end());
        for (auto position = block.instructions.size(); position-- > 0;) {
            const auto index = block.instructions[position];
            live_after[index] = live;
            const auto effects = analyze(trim(lines[index]));
            for (const auto def : effects.defs) {
                live.erase(def);
            }
            for (const auto use : effects.uses) {
                live.insert(use);
            }
        }
    }

    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (const auto& block : flow.blocks) {
        for (std::size_t position = 0; position < block.instructions.size();
             ++position) {
            const auto index = block.instructions[position];
            const auto move = trim(code_of(lines[index]));
            if (move.rfind("MOV ", 0) != 0) {
                continue;
            }
            const auto comma = move.find(',');
            if (comma == std::string_view::npos) {
                continue;
            }
            const int destination = kr32_register_number(move.substr(4, comma - 4));
            const int source = kr32_register_number(move.substr(comma + 1));
            if (destination < 0 || destination > 3 || source < 12 || source > 15 ||
                destination == source) {
                continue;
            }
            if (live_after[index].find(source) != live_after[index].end()) {
                continue;
            }
            const std::string destination_text = "R" + std::to_string(destination);
            const std::string source_text = "R" + std::to_string(source);
            for (std::size_t back = position; back-- > 0;) {
                const auto candidate_index = block.instructions[back];
                const auto candidate = trim(code_of(lines[candidate_index]));
                if (candidate.empty()) {
                    continue;
                }
                const auto mnemonic = mnemonic_of(candidate);
                if (is_control_flow(mnemonic)) {
                    break;
                }
                if (mentions(candidate, source_text)) {
                    // The first instruction after the move that mentions the
                    // scratch must define it without reading it, and must be a
                    // three-operand ALU operation. The producer may read the
                    // destination: it writes it after reading its operands.
                    if (!is_alu_producer(mnemonic) ||
                        first_operand_of(candidate) != source_text) {
                        break;
                    }
                    const auto comma_at = candidate.find(',');
                    if (comma_at == std::string_view::npos ||
                        mentions(candidate.substr(comma_at), source_text)) {
                        break;
                    }
                } else {
                    // Nothing between the producer and the move may touch the
                    // destination: its earlier value must survive until the move
                    // replaced it.
                    if (mentions(candidate, destination_text)) {
                        break;
                    }
                    continue;
                }
                // Rewrite the destination token in place, keeping indentation
                // and any trailing comment.
                const auto raw = lines[candidate_index];
                const auto mnemonic_start = raw.find_first_not_of(" \t");
                const auto space = mnemonic_start == std::string::npos
                                       ? std::string::npos
                                       : raw.find_first_of(" \t", mnemonic_start);
                if (space == std::string::npos) {
                    break;
                }
                const auto operand_start = raw.find_first_not_of(" \t", space);
                const auto operand_end =
                    operand_start == std::string::npos
                        ? std::string::npos
                        : raw.find_first_of(",; \t", operand_start);
                if (operand_start == std::string::npos ||
                    operand_end == std::string::npos) {
                    break;
                }
                replacements[candidate_index] = raw;
                replacements[candidate_index].replace(
                    operand_start, operand_end - operand_start, destination_text);
                dead[index] = true;
                break;
            }
        }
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

std::string fold_address_arithmetic(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    const auto mention_count = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    const auto first_operand = [](std::string_view text, std::string& operand) {
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            return false;
        }
        auto rest = trim(text.substr(space + 1));
        const auto comma = rest.find(',');
        operand = std::string(trim(rest.substr(0, comma)));
        return true;
    };
    const auto writes = [&](std::string_view text, std::string_view reg) {
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            return false;
        }
        const auto mnemonic = text.substr(0, space);
        if (mnemonic == "STORE" || mnemonic == "STORE8" ||
            mnemonic == "STORE16" || mnemonic == "CMP" ||
            mnemonic == "PUSH" || mnemonic == "RET" || mnemonic == "HALT" ||
            mnemonic == "FSTORE.W" || mnemonic == "FSTORE.D") {
            return false;
        }
        std::string operand;
        return first_operand(text, operand) && operand == reg;
    };
    const auto is_access = [](std::string_view mnemonic) {
        return mnemonic == "STORE" || mnemonic == "STORE8" ||
               mnemonic == "STORE16" || mnemonic == "LOAD" ||
               mnemonic == "LOAD8U" || mnemonic == "LOAD8S" ||
               mnemonic == "LOAD16U" || mnemonic == "LOAD16S";
    };
    std::vector<bool> remove(lines.size(), false);
    std::vector<std::string> replacement(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        std::string destination;
        std::string base;
        std::int64_t offset = 0;
        if (text.rfind("MOV ", 0) == 0) {
            const auto comma = text.find(',');
            if (comma == std::string_view::npos ||
                !register_name(text.substr(4, comma - 4), destination) ||
                !register_name(text.substr(comma + 1), base)) {
                continue;
            }
        } else if (text.rfind("ADD ", 0) == 0) {
            const auto first = text.find(',');
            const auto second =
                first == std::string_view::npos ? std::string_view::npos
                                                : text.find(',', first + 1);
            if (first == std::string_view::npos || second == std::string_view::npos ||
                !register_name(text.substr(4, first - 4), destination) ||
                !register_name(text.substr(first + 1, second - first - 1), base)) {
                continue;
            }
            auto immediate = trim(text.substr(second + 1));
            if (immediate.empty() || immediate.front() != '#') {
                continue;
            }
            const std::string immediate_text(immediate.substr(1));
            char* end = nullptr;
            const auto parsed =
                std::strtoll(immediate_text.c_str(), &end, 0);
            if (end == nullptr || *end != '\0') {
                continue;
            }
            offset = parsed;
        } else {
            continue;
        }
        if (destination == base) {
            // `ADD Rd,Rd,#off` keeps the base in Rd; `MOV Rd,Rd` is a no-op.
            if (text.rfind("MOV ", 0) == 0) {
                continue;
            }
        }
        std::size_t access = index + 1;
        bool blocked = false;
        while (access < lines.size()) {
            const auto candidate = trim(lines[access]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++access;
                continue;
            }
            if (is_label(candidate)) {
                blocked = true;
                break;
            }
            if (candidate.rfind("MOV ", 0) == 0) {
                const auto comma = candidate.find(',');
                std::string moved;
                if (comma == std::string_view::npos ||
                    !register_name(candidate.substr(4, comma - 4), moved)) {
                    blocked = true;
                    break;
                }
                const auto source = trim(candidate.substr(comma + 1));
                if (source.empty() || source.front() != '#' ||
                    moved == base || moved == destination) {
                    blocked = true;
                    break;
                }
                ++access;
                continue;
            }
            break;
        }
        if (blocked || access >= lines.size()) {
            continue;
        }
        const auto access_text = trim(lines[access]);
        const auto space = access_text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = access_text.substr(0, space);
        if (!is_access(mnemonic)) {
            continue;
        }
        const auto comma = access_text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        const auto address = trim(access_text.substr(comma + 1));
        if (address != "[" + destination + "]") {
            continue;
        }
        bool dead = false;
        for (std::size_t next = access + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                const auto name = label_name(candidate);
                const bool function_end =
                    (name.size() > 4 &&
                     name.compare(name.size() - 4, 4, ".ret") == 0) ||
                    (name.size() > 4 &&
                     name.compare(name.size() - 4, 4, ".end") == 0);
                if (function_end) {
                    dead = destination != "R0" && destination != "R1";
                }
                break;
            }
            const auto next_space = candidate.find_first_of(" \t");
            const auto next_mnemonic =
                next_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, next_space);
            if (next_mnemonic == "RET" || next_mnemonic == "HALT") {
                dead = destination != "R0" && destination != "R1";
                break;
            }
            if (next_mnemonic == "CALL" || next_mnemonic == "BRA" ||
                (next_mnemonic.size() > 1 && next_mnemonic.front() == 'J')) {
                break;
            }
            if (mention_count(candidate, destination) == 0) {
                continue;
            }
            dead = writes(candidate, destination);
            break;
        }
        if (!dead) {
            continue;
        }
        std::string new_address = "[" + base;
        if (offset != 0) {
            new_address += offset > 0 ? " + " : " - ";
            new_address += std::to_string(offset > 0 ? offset : -offset);
        }
        new_address += "]";
        replacement[access] =
            "        " + std::string(access_text.substr(0, comma + 1)) + " " +
            new_address;
        remove[index] = true;
    }
    // Collapse `MOV Rd,Rb; MOV Rb,#imm; STORE Rb,[Rd+off]` by moving the
    // constant to a dead caller-saved register and keeping Rb as the base.
    const auto scratch_dead = [&](std::size_t store, std::string_view reg) {
        for (std::size_t next = store + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                continue;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic == "RET" || mnemonic == "HALT") {
                return true;
            }
            if (mention_count(candidate, reg) != 0) {
                return writes(candidate, reg);
            }
        }
        return true;
    };
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        if (text.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string base;
        if (!register_name(text.substr(4, comma - 4), destination) ||
            !register_name(text.substr(comma + 1), base) ||
            destination == base) {
            continue;
        }
        std::size_t value_line = lines.size();
        std::size_t store_line = lines.size();
        for (std::size_t next = index + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                break;
            }
            if (candidate.rfind("MOV " + base + ", #", 0) == 0 &&
                value_line == lines.size()) {
                value_line = next;
                continue;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, space);
            if (mnemonic == "STORE" && space != std::string_view::npos) {
                const auto store_comma = candidate.find(',');
                if (store_comma == std::string_view::npos) {
                    break;
                }
                std::string source;
                if (!register_name(
                        candidate.substr(space + 1,
                                         store_comma - space - 1),
                        source) ||
                    source != base) {
                    break;
                }
                const auto address = trim(candidate.substr(store_comma + 1));
                if (address.rfind("[" + destination, 0) != 0 ||
                    address.back() != ']') {
                    break;
                }
                store_line = next;
            }
            break;
        }
        if (value_line == lines.size() || store_line == lines.size()) {
            continue;
        }
        if (!scratch_dead(store_line, destination)) {
            continue;
        }
        std::string scratch;
        for (const auto* candidate :
             {"R2", "R3", "R4", "R5", "R6", "R12", "R14", "R15"}) {
            if (scratch_dead(store_line, candidate)) {
                scratch = candidate;
                break;
            }
        }
        if (scratch.empty()) {
            continue;
        }
        std::string value_text = lines[value_line];
        const auto value_at = value_text.find(base, value_text.find("MOV"));
        if (value_at == std::string::npos) {
            continue;
        }
        value_text.replace(value_at, base.size(), scratch);
        std::string store_text = lines[store_line];
        const auto source_at = store_text.find(base, store_text.find("STORE"));
        const auto address_at = store_text.find("[" + destination);
        if (source_at == std::string::npos || address_at == std::string::npos) {
            continue;
        }
        store_text.replace(address_at + 1, destination.size(), base);
        store_text.replace(source_at, base.size(), scratch);
        replacement[value_line] = value_text;
        replacement[store_line] = store_text;
        remove[index] = true;
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (remove[index]) {
            continue;
        }
        result += replacement[index].empty() ? lines[index] : replacement[index];
        result += '\n';
    }
    return result;
}

std::string reuse_constant_registers(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    std::unordered_map<std::string, std::int64_t> known;
    std::vector<bool> remove(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        if (text.empty() || is_comment(text)) {
            continue;
        }
        if (is_label(text)) {
            if (label_name(text).rfind(".Ldbg.", 0) != 0) {
                known.clear();
            }
            continue;
        }
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            known.clear();
            continue;
        }
        const auto mnemonic = text.substr(0, space);
        if (mnemonic == "CALL" || mnemonic == "RET" || mnemonic == "HALT" ||
            mnemonic == "BRA" || mnemonic == "SYSCALL" ||
            (mnemonic.size() > 1 && mnemonic.front() == 'J')) {
            known.clear();
            continue;
        }
        if (mnemonic == "MOV") {
            const auto comma = text.find(',');
            if (comma == std::string_view::npos) {
                known.clear();
                continue;
            }
            std::string destination;
            if (!register_name(text.substr(4, comma - 4), destination)) {
                known.clear();
                continue;
            }
            const auto source = trim(text.substr(comma + 1));
            if (!source.empty() && source.front() == '#') {
                const std::string immediate(source.substr(1));
                char* end = nullptr;
                const auto value = std::strtoll(immediate.c_str(), &end, 0);
                if (end == nullptr || *end != '\0') {
                    known.erase(destination);
                    continue;
                }
                const auto existing = known.find(destination);
                if (existing != known.end() && existing->second == value) {
                    remove[index] = true;
                } else {
                    known[destination] = value;
                }
                continue;
            }
            std::string source_register;
            if (register_name(source, source_register)) {
                const auto source_value = known.find(source_register);
                if (source_value != known.end()) {
                    known[destination] = source_value->second;
                } else {
                    known.erase(destination);
                }
            } else {
                known.erase(destination);
            }
            continue;
        }
        if (mnemonic == "STORE" || mnemonic == "STORE8" ||
            mnemonic == "STORE16") {
            continue;
        }
        known.clear();
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (!remove[index]) {
            result += lines[index];
            result += '\n';
        }
    }
    return result;
}

std::string coalesce_store_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    const auto mention_count = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || !(text[at - 1] >= '0' && text[at - 1] <= '9');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string source;
        if (!register_name(move.substr(4, move_comma - 4), destination) ||
            !register_name(move.substr(move_comma + 1), source)) {
            continue;
        }
        std::size_t store = index + 1;
        while (store < lines.size()) {
            const auto candidate = trim(lines[store]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++store;
                continue;
            }
            break;
        }
        if (store >= lines.size()) {
            continue;
        }
        const auto text = trim(lines[store]);
        const auto operation_space = text.find_first_of(" \t");
        const auto operation_mnemonic =
            operation_space == std::string_view::npos
                ? text
                : text.substr(0, operation_space);
        const bool is_store = operation_mnemonic == "STORE" ||
                              operation_mnemonic == "STORE8" ||
                              operation_mnemonic == "STORE16";
        const bool is_load = operation_mnemonic == "LOAD" ||
                             operation_mnemonic == "LOAD8U" ||
                             operation_mnemonic == "LOAD8S" ||
                             operation_mnemonic == "LOAD16U" ||
                             operation_mnemonic == "LOAD16S";
        if (!is_store && !is_load) {
            continue;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string store_value;
        std::string load_destination;
        if (is_store) {
            store_value = std::string(trim(text.substr(
                operation_mnemonic.size(),
                comma - operation_mnemonic.size())));
        } else {
            load_destination = std::string(trim(text.substr(
                operation_mnemonic.size(),
                comma - operation_mnemonic.size())));
        }
        auto address = trim(text.substr(comma + 1));
        if (address.size() < 2 || address.front() != '[') {
            continue;
        }
        bool changed = false;
        if (is_store && store_value == destination) {
            store_value = source;
            changed = true;
        }
        std::string rewritten_address(address);
        for (auto at = rewritten_address.find(destination);
             at != std::string::npos;
             at = rewritten_address.find(destination, at + source.size())) {
            const bool before_ok = at == 0 || rewritten_address[at - 1] != 'R';
            const auto after = at + destination.size();
            const bool after_ok =
                after >= rewritten_address.size() ||
                !(rewritten_address[after] >= '0' && rewritten_address[after] <= '9');
            if (before_ok && after_ok) {
                rewritten_address.replace(at, destination.size(), source);
                changed = true;
            }
        }
        if (!changed) {
            continue;
        }
        bool safe = false;
        for (std::size_t next = store + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                break;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic == "RET" || mnemonic == "HALT") {
                safe = destination != "R0";
                break;
            }
            if (mnemonic == "CALL" || mnemonic == "BRA" ||
                (mnemonic.size() > 1 && mnemonic.front() == 'J')) {
                break;
            }
            if (!mention_count(candidate, destination)) {
                continue;
            }
            if (mention_count(candidate, destination) != 1) {
                break;
            }
            if (mnemonic == "MOV" || mnemonic == "LOAD" ||
                mnemonic == "LOAD8U" || mnemonic == "LOAD8S" ||
                mnemonic == "LOAD16U" || mnemonic == "LOAD16S" ||
                mnemonic == "LEA" || mnemonic == "ADD" || mnemonic == "SUB" ||
                mnemonic == "MUL" || mnemonic == "AND" || mnemonic == "OR" ||
                mnemonic == "XOR" || mnemonic == "SHL" || mnemonic == "SHR" ||
                mnemonic == "SAR" || mnemonic == "NEG" || mnemonic == "NOT" ||
                mnemonic == "POP") {
                const auto first_comma = candidate.find(',');
                const auto first_operand = trim(candidate.substr(
                    mnemonic.size(), first_comma == std::string_view::npos
                                          ? std::string_view::npos
                                          : first_comma - mnemonic.size()));
                std::string written;
                safe = register_name(first_operand, written) &&
                       written == destination;
            }
            break;
        }
        if (safe) {
            dead[index] = true;
        }
        replacements[store] =
            is_store ? "        " + std::string(operation_mnemonic) + " " +
                           store_value + ", " + rewritten_address
                     : "        " + std::string(operation_mnemonic) + " " +
                           load_destination + ", " + rewritten_address;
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

std::string combine_move_arithmetic(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    const auto is_combining = [](std::string_view mnemonic) {
        return mnemonic == "ADD" || mnemonic == "SUB" || mnemonic == "MUL" ||
               mnemonic == "AND" || mnemonic == "OR" || mnemonic == "XOR" ||
               mnemonic == "SHL" || mnemonic == "SHR" || mnemonic == "SAR";
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string source;
        if (!register_name(move.substr(4, move_comma - 4), destination) ||
            !register_name(move.substr(move_comma + 1), source)) {
            continue;
        }
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++next;
                continue;
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        const auto operation = trim(lines[next]);
        const auto space = operation.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = operation.substr(0, space);
        if (!is_combining(mnemonic)) {
            continue;
        }
        const auto first = operation.find(',', space);
        const auto second =
            first == std::string_view::npos ? std::string_view::npos
                                            : operation.find(',', first + 1);
        if (first == std::string_view::npos || second == std::string_view::npos) {
            continue;
        }
        std::string operation_destination;
        std::string operation_source;
        if (!register_name(operation.substr(space, first - space),
                           operation_destination) ||
            !register_name(operation.substr(first + 1, second - first - 1),
                           operation_source) ||
            operation_destination != destination ||
            operation_source != destination) {
            continue;
        }
        const auto third = trim(operation.substr(second + 1));
        if (third.empty()) {
            continue;
        }
        std::string third_operand(third);
        if (third_operand == destination) {
            third_operand = source;
        }
        replacements[next] = "        " + std::string(mnemonic) + " " +
                             destination + ", " + source + ", " + third_operand;
        dead[index] = true;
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

std::string coalesce_store_sources(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_name = [](std::string_view text, std::string& reg) {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return false;
        }
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
        }
        reg = std::string(text);
        return true;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        if (text.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string destination;
        std::string source;
        if (!register_name(text.substr(4, comma - 4), destination) ||
            !register_name(text.substr(comma + 1), source) || destination != "R0") {
            continue;
        }
        std::size_t store = index + 1;
        while (store < lines.size()) {
            const auto candidate = trim(lines[store]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                ++store;
                continue;
            }
            break;
        }
        if (store >= lines.size()) {
            continue;
        }
        const auto store_text = trim(lines[store]);
        const auto store_space = store_text.find_first_of(" \t");
        if (store_space == std::string_view::npos) {
            continue;
        }
        const auto store_mnemonic = store_text.substr(0, store_space);
        if (store_mnemonic != "STORE" && store_mnemonic != "STORE8" &&
            store_mnemonic != "STORE16" && store_mnemonic != "STORE32") {
            continue;
        }
        const auto store_comma = store_text.find(',');
        if (store_comma == std::string_view::npos) {
            continue;
        }
        std::string store_register;
        if (!register_name(store_text.substr(
                               store_space, store_comma - store_space),
                           store_register) ||
            store_register != destination) {
            continue;
        }
        bool safe = false;
        for (std::size_t next = store + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || is_comment(candidate) ||
                (is_label(candidate) &&
                 label_name(candidate).rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (is_label(candidate)) {
                break;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic == "RET" || mnemonic == "HALT") {
                safe = destination != "R0";
                break;
            }
            if (mnemonic == "CALL" || mnemonic == "BRA" ||
                (mnemonic.size() > 1 && mnemonic.front() == 'J') ||
                is_label(candidate)) {
                break;
            }
            if (candidate.find(destination) == std::string_view::npos) {
                continue;
            }
            std::size_t mentions = 0;
            for (auto at = candidate.find(destination); at != std::string_view::npos;
                 at = candidate.find(destination, at + destination.size())) {
                ++mentions;
            }
            if (mentions != 1) {
                // More than one mention means the instruction also reads R0;
                // the old value is still live.
                break;
            }
            // Only a write to R0 itself makes the move dead; a read, or a
            // write to some other register that merely mentions R0, does not.
            const bool writes_destination =
                mnemonic == "MOV" || mnemonic == "LOAD" ||
                mnemonic == "LOAD8U" || mnemonic == "LOAD8S" ||
                mnemonic == "LOAD16U" || mnemonic == "LOAD16S" ||
                mnemonic == "LEA" || mnemonic == "ADD" || mnemonic == "SUB" ||
                mnemonic == "MUL" || mnemonic == "DIVS" || mnemonic == "DIVU" ||
                mnemonic == "MODS" || mnemonic == "MODU" || mnemonic == "AND" ||
                mnemonic == "OR" || mnemonic == "XOR" || mnemonic == "SHL" ||
                mnemonic == "SHR" || mnemonic == "SAR" || mnemonic == "NEG" ||
                mnemonic == "NOT" || mnemonic == "POP";
            if (writes_destination) {
                const auto first_comma = candidate.find(',');
                const auto first_operand = trim(candidate.substr(
                    mnemonic.size(), first_comma == std::string_view::npos
                                          ? std::string_view::npos
                                          : first_comma - mnemonic.size()));
                safe = first_operand == destination;
            }
            break;
        }
        if (!safe) {
            continue;
        }
        std::string rewritten = lines[store];
        const auto prefix = std::string(store_mnemonic) + " ";
        const auto position = rewritten.find(prefix);
        if (position == std::string::npos) {
            continue;
        }
        const auto source_position = position + prefix.size();
        if (rewritten.compare(source_position, destination.size(),
                              destination) != 0) {
            continue;
        }
        rewritten.replace(source_position, destination.size(), source);
        replacements[store] = rewritten;
        dead[index] = true;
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

std::string propagate_copies(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::string result;
    int value_ids[16];
    int next_value = 1;
    const auto reset_all = [&]() {
        for (int& id : value_ids) {
            id = next_value++;
        }
    };
    reset_all();
    const auto parse_register = [](std::string_view text) -> int {
        text = trim(text);
        if (text.size() < 2 || text.front() != 'R') {
            return -1;
        }
        int number = 0;
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return -1;
            }
            number = number * 10 + (text[index] - '0');
        }
        return number < 16 ? number : -1;
    };
    const auto is_branch = [](std::string_view mnemonic) {
        return mnemonic == "JMP" || mnemonic == "BRA" || mnemonic == "JZ" ||
               mnemonic == "JNZ" || mnemonic == "JCS" || mnemonic == "JNC" ||
               mnemonic == "JGT" || mnemonic == "JGE" || mnemonic == "JLT" ||
               mnemonic == "JLE";
    };
    const auto writes_destination = [](std::string_view mnemonic) {
        return mnemonic == "LOAD" || mnemonic == "LOAD8U" ||
               mnemonic == "LOAD8S" || mnemonic == "LOAD16U" ||
               mnemonic == "LOAD16S" || mnemonic == "LEA" ||
               mnemonic == "ADD" || mnemonic == "SUB" ||
               mnemonic == "MUL" || mnemonic == "DIVS" ||
               mnemonic == "DIVU" || mnemonic == "MODS" ||
               mnemonic == "MODU" || mnemonic == "AND" || mnemonic == "OR" ||
               mnemonic == "XOR" || mnemonic == "SHL" || mnemonic == "SHR" ||
               mnemonic == "SAR" || mnemonic == "NEG" || mnemonic == "NOT" ||
               mnemonic == "POP";
    };
    while (std::getline(input, line)) {
        const auto text = trim(line);
        if (text.empty() || is_comment(text)) {
            result += line;
            result += '\n';
            continue;
        }
        if (is_label(text)) {
            const auto name = label_name(text);
            // A `.Ldbg` label only names a source line; control flows straight
            // through it. Every other label is a possible branch target.
            if (name.rfind(".Ldbg.", 0) != 0) {
                reset_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        const auto space = text.find_first_of(" \t");
        const auto mnemonic = space == std::string_view::npos
                                  ? text
                                  : text.substr(0, space);
        if (mnemonic == "MOV") {
            const auto comma = text.find(',');
            if (comma != std::string_view::npos) {
                const auto destination = parse_register(text.substr(4, comma - 4));
                const auto source = parse_register(text.substr(comma + 1));
                if (destination >= 0) {
                    if (source >= 0) {
                        if (value_ids[destination] == value_ids[source]) {
                            continue;
                        }
                        value_ids[destination] = value_ids[source];
                    } else {
                        value_ids[destination] = next_value++;
                    }
                }
            }
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "CALL") {
            // Caller-saved: R0-R6 and R12-R15. R7 is FP, R8-R11 survive, and
            // R11 is the thread pointer.
            for (int reg = 0; reg <= 6; ++reg) {
                value_ids[reg] = next_value++;
            }
            for (int reg = 12; reg <= 15; ++reg) {
                value_ids[reg] = next_value++;
            }
            result += line;
            result += '\n';
            continue;
        }
        if (is_branch(mnemonic) || mnemonic == "RET" || mnemonic == "HALT" ||
            mnemonic == "SYSCALL") {
            reset_all();
            result += line;
            result += '\n';
            continue;
        }
        if (writes_destination(mnemonic)) {
            const auto comma = text.find(',');
            const auto destination =
                parse_register(text.substr(mnemonic.size(),
                                           comma == std::string_view::npos
                                               ? std::string_view::npos
                                               : comma - mnemonic.size()));
            if (destination >= 0) {
                value_ids[destination] = next_value++;
            }
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "STORE" || mnemonic == "CMP" || mnemonic == "PUSH") {
            // Read-only for integer registers.
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic.size() > 1 && mnemonic.front() == 'F') {
            // Most floating instructions name an F register, but a conversion
            // such as `FCVT.W.D R0, F0` writes an integer destination.
            const auto comma = text.find(',');
            const auto destination =
                parse_register(text.substr(mnemonic.size(),
                                           comma == std::string_view::npos
                                               ? std::string_view::npos
                                               : comma - mnemonic.size()));
            if (destination >= 0) {
                value_ids[destination] = next_value++;
            }
            result += line;
            result += '\n';
            continue;
        }
        // A directive or an unknown form may write anything.
        reset_all();
        result += line;
        result += '\n';
    }
    return result;
}

std::string remove_redundant_jumps(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto target = branch_target(lines[index]);
        if (target.empty()) {
            continue;
        }
        // Look past labels and comments: control falling through them still
        // reaches the branch's target, so the branch itself is dead.
        for (std::size_t next = index + 1; next < lines.size(); ++next) {
            if (is_comment(lines[next])) {
                continue;
            }
            if (!is_label(lines[next])) {
                break;
            }
            if (label_name(lines[next]) == target) {
                dead[index] = true;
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

std::string forward_kr16_store_loads(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    // `ST [SP+2], R1` and `LD R0, [SP+2]`, with the subword forms matching each
    // other. The address spelling must be identical, so two frame bases are
    // never confused.
    const auto parse_store = [](std::string_view text, std::string& address,
                                std::string& reg, bool& subword) {
        text = trim(text);
        if (text.rfind("ST ", 0) == 0) {
            subword = false;
            text.remove_prefix(3);
        } else if (text.rfind("STB ", 0) == 0) {
            subword = true;
            text.remove_prefix(4);
        } else {
            return false;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        address = std::string(trim(text.substr(0, comma)));
        reg = std::string(trim(text.substr(comma + 1)));
        return !address.empty() && !reg.empty();
    };
    const auto parse_load = [](std::string_view text, std::string& address,
                               std::string& reg, bool& subword) {
        text = trim(text);
        if (text.rfind("LD ", 0) == 0) {
            subword = false;
            text.remove_prefix(3);
        } else if (text.rfind("LDB ", 0) == 0) {
            subword = true;
            text.remove_prefix(4);
        } else {
            return false;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        reg = std::string(trim(text.substr(0, comma)));
        address = std::string(trim(text.substr(comma + 1)));
        return !address.empty() && !reg.empty();
    };
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        std::string address;
        std::string reg;
        bool subword = false;
        if (!parse_store(lines[index], address, reg, subword)) {
            continue;
        }
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto text = trim(lines[next]);
            if (text.empty() || is_comment(text)) {
                ++next;
                continue;
            }
            if (is_label(text)) {
                const auto name = label_name(text);
                const bool entry_label =
                    name.size() > 6 &&
                    name.compare(name.size() - 6, 6, ".entry") == 0;
                if (name.rfind(".Ldbg.", 0) == 0 || entry_label) {
                    ++next;
                    continue;
                }
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        std::string load_address;
        std::string load_reg;
        bool load_subword = false;
        if (parse_load(lines[next], load_address, load_reg, load_subword) &&
            load_address == address && load_reg == reg &&
            load_subword == subword) {
            dead[next] = true;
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

}  // namespace krc::backend
