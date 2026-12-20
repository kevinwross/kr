#include "krdbg/image_map.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace krdbg {
namespace {

constexpr std::string_view kSectionHeader = "section address size";
constexpr std::string_view kSymbolHeader = "symbol value size binding";
constexpr std::size_t kMaxFields = 5;

bool is_space(char character) {
    return character == ' ' || character == '\t' || character == '\r' ||
           character == '\v' || character == '\f';
}

std::string_view trim(std::string_view text) {
    std::size_t begin = 0;
    while (begin < text.size() && is_space(text[begin])) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin && is_space(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

struct Line {
    std::size_t number = 0;
    std::string_view text;
};

// Non-blank lines with their 1-based map line numbers; blank lines are skipped
// but still counted.
std::vector<Line> content_lines(std::string_view text) {
    std::vector<Line> lines;
    std::size_t number = 1;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t newline = text.find('\n', start);
        const std::size_t stop =
            newline == std::string_view::npos ? text.size() : newline;
        const std::string_view line =
            trim(text.substr(start, stop - start));
        if (!line.empty()) {
            lines.push_back(Line{number, line});
        }
        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
        ++number;
    }
    return lines;
}

struct Fields {
    std::array<std::string_view, kMaxFields> items{};
    std::size_t count = 0;
    bool too_many = false;
};

Fields split_fields(std::string_view line) {
    Fields fields;
    std::size_t position = 0;
    while (position < line.size()) {
        while (position < line.size() && is_space(line[position])) {
            ++position;
        }
        if (position == line.size()) {
            break;
        }
        const std::size_t begin = position;
        while (position < line.size() && !is_space(line[position])) {
            ++position;
        }
        if (fields.count == kMaxFields) {
            fields.too_many = true;
            break;
        }
        fields.items[fields.count++] = line.substr(begin, position - begin);
    }
    return fields;
}

constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();

bool parse_hex(std::string_view token, std::uint64_t& value) {
    if (token.size() < 3 || token[0] != '0' ||
        (token[1] != 'x' && token[1] != 'X')) {
        return false;
    }
    std::uint64_t result = 0;
    for (const char character : token.substr(2)) {
        std::uint64_t digit = 0;
        if (character >= '0' && character <= '9') {
            digit = static_cast<std::uint64_t>(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            digit = static_cast<std::uint64_t>(character - 'a' + 10);
        } else if (character >= 'A' && character <= 'F') {
            digit = static_cast<std::uint64_t>(character - 'A' + 10);
        } else {
            return false;
        }
        if (result > (kMaxU64 - digit) / 16) {
            return false;
        }
        result = result * 16 + digit;
    }
    value = result;
    return true;
}

bool parse_decimal(std::string_view token, std::uint64_t& value) {
    if (token.empty()) {
        return false;
    }
    std::uint64_t result = 0;
    for (const char character : token) {
        if (character < '0' || character > '9') {
            return false;
        }
        const std::uint64_t digit = static_cast<std::uint64_t>(character - '0');
        if (result > (kMaxU64 - digit) / 10) {
            return false;
        }
        result = result * 10 + digit;
    }
    value = result;
    return true;
}

std::string quoted(std::string_view token) {
    return "'" + std::string(token) + "'";
}

ImageMapParseResult failure(std::string_view raw, std::size_t line,
                            std::string message) {
    ImageMapParseResult result;
    result.ok = false;
    result.map.raw = std::string(raw);
    result.diagnostic.line = line;
    result.diagnostic.message = std::move(message);
    return result;
}

bool parse_header(std::string_view text, const Line& line, ImageMap& map,
                  ImageMapParseResult& failed) {
    const Fields fields = split_fields(line.text);
    if (fields.too_many) {
        failed = failure(text, line.number,
                         "expected header 'base=0x<address> entry=0x<address>'");
        return false;
    }
    bool have_base = false;
    bool have_entry = false;
    for (std::size_t index = 0; index < fields.count; ++index) {
        const std::string_view field = fields.items[index];
        if (field.starts_with("base=")) {
            if (have_base) {
                failed = failure(text, line.number, "duplicate 'base=' in header");
                return false;
            }
            if (!parse_hex(field.substr(5), map.base)) {
                failed = failure(text, line.number,
                                 "invalid base " + quoted(field.substr(5)) +
                                     " (expected 0x-prefixed hex)");
                return false;
            }
            have_base = true;
        } else if (field.starts_with("entry=")) {
            if (have_entry) {
                failed =
                    failure(text, line.number, "duplicate 'entry=' in header");
                return false;
            }
            if (!parse_hex(field.substr(6), map.entry)) {
                failed = failure(text, line.number,
                                 "invalid entry " + quoted(field.substr(6)) +
                                     " (expected 0x-prefixed hex)");
                return false;
            }
            have_entry = true;
        } else {
            failed = failure(text, line.number,
                             "unexpected header field " + quoted(field));
            return false;
        }
    }
    if (!have_base) {
        failed = failure(text, line.number, "header is missing 'base='");
        return false;
    }
    if (!have_entry) {
        failed = failure(text, line.number, "header is missing 'entry='");
        return false;
    }
    return true;
}

} // namespace

bool is_debug_only_section(std::string_view name, std::uint64_t address) {
    if (address == 0) {
        return true;
    }
    return name == ".kdbg" || name.starts_with(".debug");
}

ImageMapParseResult parse_image_map(std::string_view text) {
    const std::vector<Line> lines = content_lines(text);
    if (lines.empty()) {
        return failure(text, 0, "map text is empty");
    }

    ImageMap map;
    ImageMapParseResult failed;
    if (!parse_header(text, lines.front(), map, failed)) {
        return failed;
    }

    // Line an expected header would have occupied after the last content line.
    const std::size_t end_line = lines.back().number + 1;
    std::size_t next = 1;

    if (next >= lines.size()) {
        return failure(text, end_line,
                       "map is truncated: missing 'section address size' header");
    }
    if (lines[next].text != kSectionHeader) {
        return failure(text, lines[next].number,
                       "expected 'section address size' header");
    }
    ++next;

    bool have_loaded = false;
    std::uint64_t load_end = 0;
    while (next < lines.size() && lines[next].text != kSymbolHeader) {
        const Line& line = lines[next++];
        if (line.text == kSectionHeader) {
            return failure(text, line.number,
                           "unexpected second 'section address size' header");
        }
        const Fields fields = split_fields(line.text);
        if (fields.too_many || fields.count != 3) {
            return failure(text, line.number,
                           "expected section row: <name> <0xaddress> <size>");
        }
        ImageMapSection section;
        section.name = std::string(fields.items[0]);
        if (!parse_hex(fields.items[1], section.address)) {
            return failure(text, line.number,
                           "invalid section address " + quoted(fields.items[1]) +
                               " (expected 0x-prefixed hex)");
        }
        if (!parse_decimal(fields.items[2], section.size)) {
            return failure(text, line.number,
                           "invalid section size " + quoted(fields.items[2]) +
                               " (expected decimal)");
        }
        if (section.size > kMaxU64 - section.address) {
            return failure(text, line.number,
                           "section " + quoted(section.name) +
                               " address + size overflows 64 bits");
        }
        section.loaded = !is_debug_only_section(section.name, section.address);
        if (section.loaded) {
            if (map.loaded_bytes > kMaxU64 - section.size) {
                return failure(text, line.number,
                               "loaded section sizes overflow 64 bits");
            }
            map.loaded_bytes += section.size;
            const std::uint64_t section_end = section.address + section.size;
            if (!have_loaded || section_end > load_end) {
                load_end = section_end;
                have_loaded = true;
            }
        } else {
            if (map.debug_only_bytes > kMaxU64 - section.size) {
                return failure(text, line.number,
                               "debug-only section sizes overflow 64 bits");
            }
            map.debug_only_bytes += section.size;
        }
        map.sections.push_back(std::move(section));
    }

    if (next >= lines.size()) {
        return failure(
            text, end_line,
            "map is truncated: missing 'symbol value size binding' header");
    }
    // `lines[next]` is the symbol header; the rows after it are symbols.
    ++next;
    map.load_end = have_loaded ? load_end : map.base;

    while (next < lines.size()) {
        const Line& line = lines[next++];
        if (line.text == kSectionHeader) {
            return failure(
                text, line.number,
                "unexpected 'section address size' header after symbols");
        }
        if (line.text == kSymbolHeader) {
            return failure(
                text, line.number,
                "unexpected second 'symbol value size binding' header");
        }
        const Fields fields = split_fields(line.text);
        if (fields.too_many || fields.count != 4) {
            return failure(
                text, line.number,
                "expected symbol row: <name> <0xvalue> <size> <global|local>");
        }
        ImageMapSymbol symbol;
        symbol.name = std::string(fields.items[0]);
        if (!parse_hex(fields.items[1], symbol.value)) {
            return failure(text, line.number,
                           "invalid symbol value " + quoted(fields.items[1]) +
                               " (expected 0x-prefixed hex)");
        }
        if (!parse_decimal(fields.items[2], symbol.size)) {
            return failure(text, line.number,
                           "invalid symbol size " + quoted(fields.items[2]) +
                               " (expected decimal)");
        }
        if (fields.items[3] == "global") {
            symbol.global = true;
        } else if (fields.items[3] == "local") {
            symbol.global = false;
        } else {
            return failure(text, line.number,
                           "invalid binding " + quoted(fields.items[3]) +
                               " (expected 'global' or 'local')");
        }
        map.symbols.push_back(std::move(symbol));
    }

    map.raw = std::string(text);
    ImageMapParseResult result;
    result.ok = true;
    result.map = std::move(map);
    return result;
}

std::string format_image_map_diagnostic(const ImageMapDiagnostic& diagnostic) {
    if (diagnostic.line == 0) {
        return diagnostic.message;
    }
    return "line " + std::to_string(diagnostic.line) + ": " +
           diagnostic.message;
}

} // namespace krdbg
