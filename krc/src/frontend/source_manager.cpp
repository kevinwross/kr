#include "krc/frontend/source_manager.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>

namespace krc::frontend {

namespace {

// The lexical components of a path, after `lexically_normal` has removed `.`
// and `..` and collapsed repeated separators. Comparing components rather than
// strings keeps `/root` from matching `/rootless`, and the comparison is exact
// in every component (no case folding), so the result depends only on the two
// spellings the caller gave.
std::vector<std::string> components(const std::filesystem::path& path) {
    std::vector<std::string> output;
    for (const auto& part : path.lexically_normal()) {
        // A trailing separator leaves an empty final filename; it names the same
        // directory as the same path without one.
        if (part.generic_string().empty()) {
            continue;
        }
        output.push_back(part.generic_string());
    }
    return output;
}

}  // namespace

namespace {

// The components `lexically_normal` leaves for a path, after `..`/`.` removal.
// Shared by the root and the map comparisons, so both answer on the same
// normalised spelling and neither depends on where a path string came from.
std::string join_components(const std::vector<std::string>& parts) {
    std::string joined;
    for (const auto& part : parts) {
        if (!joined.empty()) {
            joined.push_back('/');
        }
        joined += part;
    }
    return joined;
}

// The portable spelling of `path` under `root`: the components after the root's,
// joined with `/`. Returns nullopt unless both are absolute and `path` is
// strictly inside `root` at a component boundary.
std::optional<std::string> relative_under(const std::filesystem::path& root,
                                          const std::filesystem::path& path) {
    if (!root.is_absolute() || !path.is_absolute()) {
        return std::nullopt;
    }
    const auto root_components = components(root);
    const auto path_components = components(path);
    if (path_components.size() <= root_components.size() ||
        !std::equal(root_components.begin(), root_components.end(),
                    path_components.begin())) {
        return std::nullopt;
    }
    return join_components(std::vector<std::string>(
        path_components.begin() + static_cast<std::ptrdiff_t>(root_components.size()),
        path_components.end()));
}

}  // namespace

namespace {

// One lookup shared by the classification and the rewrite, so the two cannot
// disagree about which option covers a path. `map` is non-null only for
// `Mapped`, and `remainder` holds the components after the covering root.
struct RecordedPathMatch {
    RecordedPathClass kind = RecordedPathClass::Relative;
    const RecordedPathMap* map = nullptr;
    std::string remainder;
};

RecordedPathMatch match_recorded_path(std::string_view root,
                                      std::span<const RecordedPathMap> maps,
                                      std::string_view path) {
    RecordedPathMatch match;
    const std::filesystem::path recorded(path);
    // An already-relative path is portable as it stands, and an absolute path is
    // the only kind a host root or map can name. Everything else is `Unmapped`
    // only if it is absolute.
    if (!recorded.is_absolute()) {
        return match;
    }
    // Root maps first: the sysroot or another external header root is mapped to
    // its stable token before the source root gets a chance to make it relative
    // to something host-specific (a staged sysroot lives under the build tree,
    // which is usually under the source root).
    for (const auto& map : maps) {
        if (map.to.empty()) {
            continue;
        }
        const auto remainder = relative_under(std::filesystem::path(map.from), recorded);
        if (!remainder) {
            continue;
        }
        match.kind = RecordedPathClass::Mapped;
        match.map = &map;
        match.remainder = *remainder;
        return match;
    }
    if (!root.empty()) {
        const auto remainder = relative_under(std::filesystem::path(root), recorded);
        if (remainder) {
            match.kind = RecordedPathClass::Rooted;
            match.remainder = *remainder;
            return match;
        }
    }
    match.kind = RecordedPathClass::Unmapped;
    return match;
}

}  // namespace

RecordedPathClass classify_recorded_path(std::string_view root,
                                         std::span<const RecordedPathMap> maps,
                                         std::string_view path) {
    return match_recorded_path(root, maps, path).kind;
}

std::string rewrite_recorded_path(std::string_view root, std::string_view path) {
    return rewrite_recorded_path(root, std::span<const RecordedPathMap>{}, path);
}

std::string rewrite_recorded_path(std::string_view root,
                                  std::span<const RecordedPathMap> maps,
                                  std::string_view path) {
    if (path.empty()) {
        return std::string(path);
    }
    const auto match = match_recorded_path(root, maps, path);
    switch (match.kind) {
    case RecordedPathClass::Mapped:
        return join_components(components(std::filesystem::path(match.map->to))) + "/" +
               match.remainder;
    case RecordedPathClass::Rooted:
        return match.remainder;
    case RecordedPathClass::Relative:
    case RecordedPathClass::Unmapped:
        break;
    }
    return std::string(path);
}

bool validate_recorded_path_map(const RecordedPathMap& map, std::string& error) {
    if (!std::filesystem::path(map.from).is_absolute()) {
        error = "root-map source '" + map.from + "' must be an absolute path";
        return false;
    }
    if (map.to.empty()) {
        error = "root-map token for '" + map.from + "' must not be empty";
        return false;
    }
    const std::filesystem::path token(map.to);
    if (token.is_absolute() || token.has_root_name()) {
        error = "root-map token '" + map.to + "' must be relative";
        return false;
    }
    const auto parts = components(token);
    if (parts.empty()) {
        error = "root-map token for '" + map.from + "' must not be empty";
        return false;
    }
    for (const auto& part : parts) {
        if (part == "." || part == "..") {
            error = "root-map token '" + map.to +
                    "' must not contain '.' or '..' components";
            return false;
        }
    }
    return true;
}

SourceFile::SourceFile(std::uint32_t id, std::string name, std::string text)
    : id_(id), name_(std::move(name)), text_(std::move(text)) {
    line_starts_.push_back(0);
    for (std::size_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') {
            line_starts_.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
}

LineColumn SourceFile::line_column(std::uint32_t offset) const {
    const auto clamped = std::min(offset, size());
    const auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), clamped);
    const auto index = static_cast<std::size_t>(std::distance(line_starts_.begin(), it) - 1);
    const auto physical_line = static_cast<std::uint32_t>(index + 1);
    std::uint32_t virtual_line = physical_line;
    for (const auto& directive : line_directives_) {
        if (directive.offset <= clamped && physical_line >= directive.next_physical_line) {
            virtual_line = directive.virtual_line + (physical_line - directive.next_physical_line);
        }
    }
    return LineColumn{
        virtual_line,
        static_cast<std::uint32_t>(clamped - line_starts_[index] + 1),
    };
}

void SourceFile::add_line_directive(std::uint32_t offset, std::uint32_t next_physical_line,
                                    std::uint32_t virtual_line, std::string file_name) {
    line_directives_.push_back(
        LineDirective{offset, next_physical_line, virtual_line, std::move(file_name)});
}

std::string_view SourceFile::display_name(std::uint32_t offset) const {
    const auto clamped = std::min(offset, size());
    std::string_view name = name_;
    for (const auto& directive : line_directives_) {
        if (directive.offset <= clamped && !directive.file_name.empty()) {
            name = directive.file_name;
        }
    }
    return name;
}

std::uint32_t SourceFile::physical_line(std::uint32_t offset) const {
    const auto clamped = std::min(offset, size());
    const auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), clamped);
    return static_cast<std::uint32_t>(std::distance(line_starts_.begin(), it));
}

std::string_view SourceFile::line_text(std::uint32_t offset) const {
    const auto clamped = std::min(offset, size());
    const auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), clamped);
    const auto index = static_cast<std::size_t>(std::distance(line_starts_.begin(), it) - 1);
    const auto start = line_starts_[index];
    const auto end = index + 1 < line_starts_.size()
                         ? line_starts_[index + 1]
                         : static_cast<std::uint32_t>(text_.size());
    auto line = std::string_view(text_).substr(start, end - start);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.remove_suffix(1);
    }
    return line;
}

std::uint32_t SourceManager::add_buffer(std::string name, std::string text) {
    if (name.empty()) {
        name = "<buffer>";
    }
    const auto id = static_cast<std::uint32_t>(files_.size());
    files_.emplace_back(id, std::move(name), std::move(text));
    return id;
}

std::optional<std::uint32_t> SourceManager::load_file(const std::filesystem::path& path,
                                                      std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "unable to open '" + path.string() + "'";
        return std::nullopt;
    }

    std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        error = "unable to read '" + path.string() + "'";
        return std::nullopt;
    }
    return add_buffer(path.string(), std::move(text));
}

const SourceFile& SourceManager::file(std::uint32_t id) const {
    if (id >= files_.size()) {
        throw std::out_of_range("source file id is out of range");
    }
    return files_[id];
}

SourceLocation SourceManager::location(std::uint32_t file_id, std::uint32_t offset) const {
    if (file_id >= files_.size()) {
        return SourceLocation{};
    }
    return SourceLocation{file_id, std::min(offset, files_[file_id].size())};
}

LineColumn SourceManager::line_column(SourceLocation location) const {
    if (!location.valid()) {
        return LineColumn{};
    }
    return file(location.file_id).line_column(location.offset);
}

std::uint32_t SourceManager::physical_line(SourceLocation location) const {
    if (!location.valid()) {
        return 0;
    }
    return file(location.file_id).physical_line(location.offset);
}

void SourceManager::add_line_directive(std::uint32_t file_id, std::uint32_t offset,
                                       std::uint32_t next_physical_line,
                                       std::uint32_t virtual_line, std::string file_name) {
    if (file_id < files_.size()) {
        files_[file_id].add_line_directive(offset, next_physical_line, virtual_line,
                                           std::move(file_name));
    }
}

std::string_view SourceManager::spelling(SourceLocation location, std::uint32_t length) const {
    if (!location.valid()) {
        return {};
    }
    const auto& source = file(location.file_id);
    const auto offset = std::min(location.offset, source.size());
    const auto available = source.size() - offset;
    const auto count = std::min(length, available);
    return std::string_view(source.text()).substr(offset, count);
}

std::string_view SourceManager::line_text(SourceLocation location) const {
    if (!location.valid()) {
        return {};
    }
    return file(location.file_id).line_text(location.offset);
}

std::string_view SourceManager::file_name(std::uint32_t file_id) const {
    if (file_id >= files_.size()) {
        return {};
    }
    return files_[file_id].name();
}

std::string_view SourceManager::file_name(SourceLocation location) const {
    if (!location.valid()) {
        return {};
    }
    return file(location.file_id).display_name(location.offset);
}

void SourceManager::set_recorded_source_root(std::string root) {
    recorded_source_root_ = std::move(root);
}

void SourceManager::set_recorded_path_maps(std::vector<RecordedPathMap> maps) {
    recorded_path_maps_ = std::move(maps);
}

void SourceManager::set_strict_recorded_paths(bool strict) {
    strict_recorded_paths_ = strict;
}

std::string SourceManager::recorded_file_name(SourceLocation location) const {
    const auto name = file_name(location);
    if (strict_recorded_paths_ &&
        classify_recorded_path(recorded_source_root_, recorded_path_maps_, name) ==
            RecordedPathClass::Unmapped) {
        // Remember each host root once: every statement in a header asks for the
        // same record, and the diagnostic names the path once.
        const auto recorded = std::find_if(
            unmapped_recorded_paths_.begin(), unmapped_recorded_paths_.end(),
            [name](const std::string& seen) { return std::string_view(seen) == name; });
        if (recorded == unmapped_recorded_paths_.end()) {
            unmapped_recorded_paths_.emplace_back(name);
        }
    }
    return rewrite_recorded_path(recorded_source_root_, recorded_path_maps_, name);
}

void SourceManager::push_include(std::uint32_t file_id) {
    static_cast<void>(file(file_id));
    include_stack_.push_back(file_id);
}

void SourceManager::pop_include() noexcept {
    if (!include_stack_.empty()) {
        include_stack_.pop_back();
    }
}

}  // namespace krc::frontend
