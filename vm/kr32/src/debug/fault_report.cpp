#include <kr32/debug/fault_report.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace kr32::debug {
namespace {

std::uint32_t read_symbol_number(const std::string& line, const char* key) {
    const std::string needle(key);
    const std::size_t at = line.find(needle);
    if (at == std::string::npos) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::strtoul(line.c_str() + at + needle.size(),
                                                    nullptr, 0));
}

}  // namespace

std::vector<FaultSymbol> load_fault_symbols(const std::string& path) {
    std::vector<FaultSymbol> symbols;
    std::ifstream input(path);
    if (!input) {
        return symbols;
    }
    std::string line;
    while (std::getline(input, line)) {
        if (line.rfind("function ", 0) != 0) {
            continue;
        }
        // The name is everything between "function " and the range, so an
        // operator spelled with spaces still parses.
        const std::size_t range = line.rfind(" 0x");
        if (range == std::string::npos) {
            continue;
        }
        FaultSymbol symbol;
        symbol.name = line.substr(9, range - 9);
        const char* numbers = line.c_str() + range + 1;
        char* parsed = nullptr;
        symbol.start = static_cast<std::uint32_t>(std::strtoul(numbers, &parsed, 0));
        if (parsed == numbers || *parsed != '-') {
            continue;
        }
        const char* end_text = parsed + 1;
        symbol.end = static_cast<std::uint32_t>(std::strtoul(end_text, &parsed, 0));
        if (parsed == end_text || symbol.end <= symbol.start) {
            continue;
        }
        symbol.frame = read_symbol_number(line, "frame=");
        symbols.push_back(std::move(symbol));
    }
    sort_fault_symbols(symbols);
    return symbols;
}

void sort_fault_symbols(std::vector<FaultSymbol>& symbols) {
    std::sort(symbols.begin(), symbols.end(),
              [](const FaultSymbol& left, const FaultSymbol& right) {
                  return left.start < right.start;
              });
}

const FaultSymbol* symbol_for(const std::vector<FaultSymbol>& symbols, std::uint32_t pc) {
    const FaultSymbol* found = nullptr;
    for (const auto& symbol : symbols) {
        if (symbol.start > pc) {
            break;
        }
        found = &symbol;
    }
    if (found == nullptr || pc >= found->end) {
        return nullptr;
    }
    return found;
}

std::string fault_label(const std::vector<FaultSymbol>& symbols, std::uint32_t pc) {
    const FaultSymbol* symbol = symbol_for(symbols, pc);
    if (symbol == nullptr) {
        return {};
    }
    if (pc == symbol->start) {
        return symbol->name;
    }
    char offset[24] = {};
    std::snprintf(offset, sizeof offset, "+0x%04x", pc - symbol->start);
    return symbol->name + offset;
}

std::vector<FaultFrame> unwind_fault(const core::Machine& machine,
                                     const std::vector<FaultSymbol>& symbols,
                                     std::uint32_t fault_pc,
                                     std::uint32_t fp,
                                     std::string& note) {
    std::vector<FaultFrame> frames;
    frames.push_back({fault_pc, fault_label(symbols, fault_pc), false});
    const std::uint64_t ram_end =
        static_cast<std::uint64_t>(machine.ram_base()) + machine.ram_size();
    std::uint32_t frame = fp;
    std::uint32_t pc = fault_pc;
    for (unsigned depth = 1; depth <= 16; ++depth) {
        const FaultSymbol* symbol = symbol_for(symbols, pc);
        if (symbol == nullptr || symbol->frame == 0) {
            note = symbol == nullptr ? "pc is not in a known function"
                                     : "function has no frame size";
            break;
        }
        if (frame == 0) {
            note = "frame pointer is zero";
            break;
        }
        if ((frame & 3U) != 0U || static_cast<std::uint64_t>(frame) + symbol->frame + 8 >
                                      ram_end) {
            note = "frame pointer is outside RAM";
            break;
        }
        std::uint32_t saved = 0;
        std::uint32_t return_pc = 0;
        if (!machine.read32(frame + symbol->frame, saved) ||
            !machine.read32(frame + symbol->frame + 4, return_pc)) {
            note = "frame is unreadable";
            break;
        }
        if (return_pc == 0) {
            note.clear();
            break;
        }
        if (saved != 0 && saved <= frame) {
            note = "frame pointer did not rise";
            frames.push_back({return_pc, fault_label(symbols, return_pc), false});
            break;
        }
        frames.push_back({return_pc, fault_label(symbols, return_pc), false});
        pc = return_pc;
        frame = saved;
    }
    return frames;
}

void scan_stack(const core::Machine& machine,
                const std::vector<FaultSymbol>& symbols,
                std::uint32_t sp,
                std::vector<FaultFrame>& frames,
                std::uint32_t window) {
    if (sp == 0) {
        return;
    }
    const std::uint64_t ram_end =
        static_cast<std::uint64_t>(machine.ram_base()) + machine.ram_size();
    const std::uint64_t limit =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(sp) + window, ram_end);
    for (std::uint32_t at = sp; static_cast<std::uint64_t>(at) + 4 <= limit; at += 4) {
        std::uint32_t word = 0;
        if (!machine.read32(at, word) || word == 0) {
            continue;
        }
        const std::string label = fault_label(symbols, word);
        if (label.empty()) {
            continue;
        }
        const bool shown = std::any_of(frames.begin(), frames.end(),
                                       [word](const FaultFrame& frame) {
                                           return frame.pc == word;
                                       });
        if (shown) {
            continue;
        }
        frames.push_back({word, label, true});
    }
}

}  // namespace kr32::debug
