#include "linker/archive.h"

#include <charconv>
#include <string_view>

namespace krc::linker {
namespace {

constexpr std::string_view kMagic = "!<arch>\n";
constexpr std::size_t kHeaderSize = 60;

std::string_view field(std::string_view header, std::size_t offset, std::size_t length) {
    return header.substr(offset, length);
}

std::string trim(std::string_view text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    return std::string(text);
}

bool parse_size(std::string_view text, std::uint64_t& value) {
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\n' || text.back() == '\r' ||
            text.back() == '\t')) {
        text.remove_suffix(1);
    }
    // ar fields are blank-padded; GNU ar left-justifies its numbers, but other
    // writers (and some GNU variants) right-justify them. Leading blanks used to
    // fail from_chars -- including on the `//` long-name table header, which
    // rejected the whole archive at the size-field parse (DGX Low).
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    if (text.empty()) {
        return false;
    }
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool member_name(std::string_view raw, std::string_view long_names,
                 std::span<const std::uint8_t> data, std::string& name,
                 std::string& error) {
    name.clear();
    if (raw.starts_with("#1/")) {
        std::uint64_t length = 0;
        if (!parse_size(raw.substr(3), length) || length > data.size()) {
            error = "archive member has an invalid extended name length";
            return false;
        }
        name.assign(reinterpret_cast<const char*>(data.data()),
                    static_cast<std::size_t>(length));
        return true;
    }
    if (raw.starts_with("/") && raw.size() > 1 && raw[1] >= '0' && raw[1] <= '9') {
        std::uint64_t offset = 0;
        if (!parse_size(raw.substr(1), offset) || offset >= long_names.size()) {
            error = "archive member long-name reference '" + std::string(raw) +
                    "' is outside the string table";
            return false;
        }
        std::size_t end = static_cast<std::size_t>(offset);
        while (end < long_names.size() && long_names[end] != '\n') {
            ++end;
        }
        name = std::string(long_names.substr(static_cast<std::size_t>(offset),
                                             end - static_cast<std::size_t>(offset)));
        while (!name.empty() && name.back() == '\r') {
            name.pop_back();
        }
        if (!name.empty() && name.back() == '/') {
            name.pop_back();
        }
        if (name.empty()) {
            error = "archive member long-name reference '" + std::string(raw) +
                    "' names an empty entry";
            return false;
        }
        return true;
    }
    name = trim(raw);
    if (!name.empty() && name.back() == '/') {
        name.pop_back();
    }
    if (name.empty()) {
        error = "archive member has an empty name";
        return false;
    }
    return true;
}

}  // namespace

bool is_archive(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= kMagic.size() &&
           std::string_view(reinterpret_cast<const char*>(bytes.data()), kMagic.size()) ==
               kMagic;
}

bool read_archive(std::span<const std::uint8_t> bytes, std::vector<ArchiveMember>& members,
                  std::string& error) {
    members.clear();
    if (!is_archive(bytes)) {
        error = "not a KRO archive";
        return false;
    }
    std::size_t position = kMagic.size();
    std::string_view long_names;
    while (position < bytes.size()) {
        if (position + kHeaderSize > bytes.size()) {
            error = "archive header is truncated";
            return false;
        }
        const std::string_view header(
            reinterpret_cast<const char*>(bytes.data() + position), kHeaderSize);
        if (header[58] != '`' || header[59] != '\n') {
            error = "archive header terminator is invalid";
            return false;
        }
        std::uint64_t size = 0;
        if (!parse_size(field(header, 48, 10), size)) {
            error = "archive member size is invalid";
            return false;
        }
        position += kHeaderSize;
        if (size > bytes.size() - position) {
            error = "archive member exceeds the file";
            return false;
        }
        const auto data = bytes.subspan(position, static_cast<std::size_t>(size));
        position += static_cast<std::size_t>(size);
        if ((size & 1u) != 0 && position < bytes.size()) {
            ++position;
        }
        const auto raw_name = field(header, 0, 16);
        const std::string trimmed_raw = trim(raw_name);
        if (trimmed_raw == "//") {
            long_names = std::string_view(reinterpret_cast<const char*>(data.data()),
                                          data.size());
            continue;
        }
        // The SVR4 symbol table is `/`; GNU's 64-bit variant is `/SYM64/`. Neither
        // is an object member.
        if (trimmed_raw == "/" || trimmed_raw == "/SYM64/") {
            continue;
        }
        std::string name;
        if (!member_name(trimmed_raw, long_names, data, name, error)) {
            return false;
        }
        std::size_t name_length = 0;
        if (trimmed_raw.starts_with("#1/")) {
            std::uint64_t length = 0;
            if (parse_size(trimmed_raw.substr(3), length) && length <= data.size()) {
                name_length = static_cast<std::size_t>(length);
            }
        }
        members.push_back({name, data.subspan(name_length)});
    }
    return true;
}

}  // namespace krc::linker
