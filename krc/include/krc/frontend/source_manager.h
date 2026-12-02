#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace krc::frontend {

struct SourceLocation {
    static constexpr std::uint32_t kInvalidFile = std::numeric_limits<std::uint32_t>::max();

    std::uint32_t file_id = kInvalidFile;
    std::uint32_t offset = 0;

    [[nodiscard]] bool valid() const noexcept { return file_id != kInvalidFile; }
    friend bool operator==(const SourceLocation&, const SourceLocation&) = default;
};

struct LineColumn {
    std::uint32_t line = 1;
    std::uint32_t column = 1;

    friend bool operator==(const LineColumn&, const LineColumn&) = default;
};

struct LineDirective {
    std::uint32_t offset = 0;
    std::uint32_t next_physical_line = 1;
    std::uint32_t virtual_line = 1;
    std::string file_name;
};

// One lexical mapping of an absolute host directory onto a portable recorded
// prefix (ADR 0020). `from` names an absolute directory the recorded paths are
// under; `to` is the `/`-separated prefix a record carries instead of it. The
// sysroot/header mapping is one of these: a build maps its staged or installed
// sysroot onto the stable token `sysroot`, so a header under it records
// `sysroot/include/stdarg.h` on every host.
//
// Entries are tried in the order they were given and the first match wins, so a
// build that maps a nested root passes it before an enclosing one.
struct RecordedPathMap {
    std::string from;
    std::string to;

    friend bool operator==(const RecordedPathMap&, const RecordedPathMap&) = default;
};

// Checks that a map can produce a portable record: `from` must be absolute and
// `to` a non-empty relative prefix whose components are neither `.` nor `..`
// (a token such as `sysroot`, or a relative path such as `external/libc`).
// Returns false and fills `error` naming the offending field otherwise.
[[nodiscard]] bool validate_recorded_path_map(const RecordedPathMap& map,
                                              std::string& error);

// How ADR 0020's recorded-path policy classifies one path (third amendment).
// The class decides both the record and whether the policy must refuse it: a
// `Mapped` or `Rooted` path is rewritten to a portable form, `Relative` is
// already portable and is copied unchanged, and `Unmapped` is the host path the
// fail-closed policy exists to catch.
enum class RecordedPathClass {
    Relative,
    Mapped,
    Rooted,
    Unmapped,
};

// Classifies `path` with the same rule `rewrite_recorded_path` applies: a
// relative (or empty) path is `Relative`; an absolute path under the first
// usable `maps` entry is `Mapped`; otherwise an absolute path under `root` is
// `Rooted`; anything else absolute is `Unmapped`. Lexical only, like the rewrite:
// no filesystem, working-directory, symlink or case dependence.
[[nodiscard]] RecordedPathClass classify_recorded_path(
    std::string_view root, std::span<const RecordedPathMap> maps, std::string_view path);

// Rewrites `path` to the portable form a debug record carries (ADR 0020):
//
// 1. the first entry of `maps` whose absolute `from` lexically contains `path`
//    maps it to `to` joined with the remainder;
// 2. otherwise, when `root` is non-empty, both are absolute, and `path` is
//    lexically under `root`, the result is the `/`-separated path relative to
//    `root`;
// 3. otherwise the result is `path` unchanged.
//
// The mapping is lexical only. It never touches the filesystem, the working
// directory, the environment or the case of a component, so two hosts that pass
// their own roots get the same relative path for the same source, and a path
// with no root or map returns exactly the input bytes. A relative path is never
// rewritten, which is what makes the compile-time and link-time stages compose.
[[nodiscard]] std::string rewrite_recorded_path(std::string_view root,
                                                std::span<const RecordedPathMap> maps,
                                                std::string_view path);

// The same rewrite with no root maps: `maps` is empty.
[[nodiscard]] std::string rewrite_recorded_path(std::string_view root,
                                                std::string_view path);

class SourceFile {
public:
    SourceFile(std::uint32_t id, std::string name, std::string text);

    [[nodiscard]] std::uint32_t id() const noexcept { return id_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    [[nodiscard]] std::uint32_t size() const noexcept {
        return static_cast<std::uint32_t>(text_.size());
    }

    [[nodiscard]] LineColumn line_column(std::uint32_t offset) const;
    [[nodiscard]] std::uint32_t physical_line(std::uint32_t offset) const;
    [[nodiscard]] std::string_view line_text(std::uint32_t offset) const;
    [[nodiscard]] std::string_view display_name(std::uint32_t offset) const;
    void add_line_directive(std::uint32_t offset, std::uint32_t next_physical_line,
                            std::uint32_t virtual_line, std::string file_name = {});

private:
    std::uint32_t id_;
    std::string name_;
    std::string text_;
    std::vector<std::uint32_t> line_starts_;
    std::vector<LineDirective> line_directives_;
};

class SourceManager {
public:
    std::uint32_t add_buffer(std::string name, std::string text);
    std::optional<std::uint32_t> load_file(const std::filesystem::path& path, std::string& error);

    [[nodiscard]] const SourceFile& file(std::uint32_t id) const;
    [[nodiscard]] std::size_t file_count() const noexcept { return files_.size(); }

    [[nodiscard]] SourceLocation location(std::uint32_t file_id, std::uint32_t offset) const;
    [[nodiscard]] LineColumn line_column(SourceLocation location) const;
    [[nodiscard]] std::uint32_t physical_line(SourceLocation location) const;
    [[nodiscard]] std::string_view spelling(SourceLocation location, std::uint32_t length) const;
    [[nodiscard]] std::string_view line_text(SourceLocation location) const;
    [[nodiscard]] std::string_view file_name(std::uint32_t file_id) const;
    [[nodiscard]] std::string_view file_name(SourceLocation location) const;

    // The root rewritten out of recorded debug paths (ADR 0020). Empty leaves
    // `recorded_file_name` equal to `file_name`. Set it before the first buffer
    // is added; the compiler sets it from `Options::source_root`.
    void set_recorded_source_root(std::string root);
    // The external roots rewritten to stable tokens before the source root is
    // applied, in match order (ADR 0020's sysroot/header mapping). Set it before
    // the first buffer is added; the compiler sets it from `Options::root_maps`.
    void set_recorded_path_maps(std::vector<RecordedPathMap> maps);
    // The fail-closed half of the recorded-path policy (ADR 0020's third
    // amendment). When enabled, `recorded_file_name` also remembers every path
    // it would record unchanged because it is absolute and covered by neither the
    // source root nor a map (`RecordedPathClass::Unmapped`, see
    // `unmapped_recorded_paths`). The compiler reports each one and refuses the
    // translation unit after lowering, before any object is written; that is the
    // only effect -- a covered path is still rewritten. Disabled by default, so a
    // `SourceManager` used outside a remap build behaves exactly as before.
    void set_strict_recorded_paths(bool strict);
    [[nodiscard]] bool strict_recorded_paths() const noexcept { return strict_recorded_paths_; }
    // The distinct absolute paths recorded unrewritten while strict: the host
    // roots a build must cover with `--root-map` or `--source-root`. The order is
    // the recording order; the compiler sorts before reporting so the diagnostic
    // order is stable.
    [[nodiscard]] const std::vector<std::string>& unmapped_recorded_paths() const noexcept {
        return unmapped_recorded_paths_;
    }
    // The path a debug record carries for `location`: `file_name(location)`
    // mapped through the recorded maps and root. Diagnostics and `__FILE__` keep
    // the physical path, which is what the user typed.
    [[nodiscard]] std::string recorded_file_name(SourceLocation location) const;

    void add_line_directive(std::uint32_t file_id, std::uint32_t offset,
                            std::uint32_t next_physical_line, std::uint32_t virtual_line,
                            std::string file_name = {});

    void push_include(std::uint32_t file_id);
    void pop_include() noexcept;
    [[nodiscard]] std::span<const std::uint32_t> include_stack() const noexcept {
        return include_stack_;
    }
    [[nodiscard]] std::uint32_t current_file() const noexcept {
        return include_stack_.empty() ? SourceLocation::kInvalidFile : include_stack_.back();
    }

private:
    std::vector<SourceFile> files_;
    std::vector<std::uint32_t> include_stack_;
    std::string recorded_source_root_;
    std::vector<RecordedPathMap> recorded_path_maps_;
    bool strict_recorded_paths_ = false;
    mutable std::vector<std::string> unmapped_recorded_paths_;
};

}  // namespace krc::frontend
