#include "project_host.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace krdbg::project {
namespace {

namespace fs = std::filesystem;

bool has_control_char(std::string_view text) {
    for (char ch : text) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte < 0x20U || byte == 0x7FU) {
            return true;
        }
    }
    return false;
}

// The comparison key for two recent roots. Windows compares paths without case,
// everywhere else with it; the stored spelling is always the first one recorded
// (project.cpp folds case only for comparison, never for display).
std::string comparison_key(std::string_view root) {
#if defined(_WIN32)
    std::string lowered(root);
    for (char& ch : lowered) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return lowered;
#else
    return std::string(root);
#endif
}

bool same_root(std::string_view left, std::string_view right) {
    return comparison_key(left) == comparison_key(right);
}

std::string leaf_name(std::string_view root) {
    const std::string leaf = fs::path(std::string(root)).filename().generic_string();
    return leaf.empty() ? std::string(root) : leaf;
}

} // namespace

std::string canonical_project_root(std::string_view path) {
    if (path.empty()) {
        return {};
    }
    std::error_code error;
    fs::path absolute = fs::absolute(fs::path(std::string(path)), error);
    if (error) {
        return {};
    }
    absolute = absolute.lexically_normal();
    std::string text = absolute.generic_string();
    // lexically_normal keeps a trailing separator for "a/b/"; the stored form
    // does not. A filesystem root ("/", "C:/") keeps its separator because the
    // shortened spelling would be relative (or drive-relative on Windows).
    while (text.size() > 1 && text.back() == '/') {
        if (text.size() == 3 && text[1] == ':') {
            break;
        }
        text.pop_back();
    }
    return text;
}

bool is_storable_project_root(std::string_view root) {
    return !root.empty() && is_absolute_path(root) && !has_control_char(root);
}

std::vector<std::string> normalize_recent_project_roots(
    const std::vector<std::string>& roots) {
    std::vector<std::string> normalized;
    normalized.reserve(std::min(roots.size(), kMaxRecentProjectRoots));
    for (const std::string& stored : roots) {
        // A stored relative entry is resolved against the reader's working
        // directory, so it cannot name the same project on two runs; drop it
        // rather than silently retargeting history.
        if (!is_absolute_path(stored)) {
            continue;
        }
        const std::string root = canonical_project_root(stored);
        if (!is_storable_project_root(root)) {
            continue;
        }
        const bool duplicate =
            std::any_of(normalized.begin(), normalized.end(),
                        [&root](const std::string& kept) {
                            return same_root(kept, root);
                        });
        if (duplicate) {
            continue;
        }
        normalized.push_back(root);
        if (normalized.size() == kMaxRecentProjectRoots) {
            break;
        }
    }
    return normalized;
}

RecentProjectEntry describe_recent_project(std::string_view root) {
    RecentProjectEntry entry;
    entry.root = canonical_project_root(root);
    if (entry.root.empty()) {
        entry.root = std::string(root);
    }
    entry.name = leaf_name(entry.root);
    const LoadResult loaded = load_project(entry.root);
    if (!loaded.ok) {
        return entry;
    }
    entry.available = true;
    entry.name = resolve_name(loaded.project, loaded.location.root);
    for (const std::string& id : target_ids()) {
        if (loaded.project.targets.find(id) != loaded.project.targets.end()) {
            entry.targets.push_back(id);
        }
    }
    return entry;
}

void ProjectHost::load(const SettingsDocument& user_document) {
    roots_ = normalize_recent_project_roots(user_document.recent_project_roots);
}

void ProjectHost::store(SettingsDocument& user_document) const {
    user_document.recent_project_roots = roots_;
}

std::vector<RecentProjectEntry> ProjectHost::recent_projects() const {
    std::vector<RecentProjectEntry> entries;
    entries.reserve(roots_.size());
    for (const std::string& root : roots_) {
        entries.push_back(describe_recent_project(root));
    }
    return entries;
}

OpenProjectResult ProjectHost::open(std::string_view folder_or_file) {
    OpenProjectResult result;
    if (folder_or_file.empty()) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "the project folder must not be empty");
        return result;
    }
    LoadResult loaded = load_project(folder_or_file);
    result.diagnostics = std::move(loaded.diagnostics);
    if (!loaded.ok) {
        return result;
    }
    result.location = loaded.location;
    result.project = std::move(loaded.project);
    result.ok = true;
    // History only follows a project that opened: a failed discovery leaves the
    // recents exactly as they were.
    record(result.location.root);
    return result;
}

bool ProjectHost::record(std::string_view root) {
    const std::string canonical = canonical_project_root(root);
    if (!is_storable_project_root(canonical)) {
        return false;
    }
    std::error_code error;
    if (!fs::is_directory(fs::path(canonical), error) || error) {
        return false;
    }
    roots_.erase(std::remove_if(roots_.begin(), roots_.end(),
                                [&canonical](const std::string& kept) {
                                    return same_root(kept, canonical);
                                }),
                 roots_.end());
    roots_.insert(roots_.begin(), canonical);
    if (roots_.size() > kMaxRecentProjectRoots) {
        roots_.resize(kMaxRecentProjectRoots);
    }
    return true;
}

bool ProjectHost::forget(std::string_view root) {
    const std::string canonical = canonical_project_root(root);
    if (canonical.empty()) {
        return false;
    }
    const std::size_t before = roots_.size();
    roots_.erase(std::remove_if(roots_.begin(), roots_.end(),
                                [&canonical](const std::string& kept) {
                                    return same_root(kept, canonical);
                                }),
                 roots_.end());
    return roots_.size() != before;
}

bool ProjectHost::contains(std::string_view root) const {
    const std::string canonical = canonical_project_root(root);
    if (canonical.empty()) {
        return false;
    }
    return std::any_of(roots_.begin(), roots_.end(),
                       [&canonical](const std::string& kept) {
                           return same_root(kept, canonical);
                       });
}

NewProjectFolderResult validate_new_project_folder(std::string_view folder) {
    NewProjectFolderResult result;
    if (folder.empty()) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "the project folder must not be empty");
        return result;
    }
    const std::string root = canonical_project_root(folder);
    if (root.empty()) {
        result.diagnostics.add_error(
            DiagnosticCode::RootNotFound, "",
            "cannot resolve \"" + std::string(folder) + "\"");
        return result;
    }
    std::error_code error;
    if (!fs::is_directory(fs::path(root), error) || error) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "\"" + root +
                                         "\" is not an existing directory");
        return result;
    }
    // A folder that already holds a project is a valid *open*, not a new
    // project: the one-project-per-root rule forbids writing a second document.
    const DiscoveryResult discovered = discover_project(root);
    if (discovered.ok) {
        result.diagnostics.add_error(
            DiagnosticCode::Conflict, "",
            "\"" + root + "\" already holds the project file \"" +
                fs::path(discovered.location.file).filename().generic_string() +
                "\"; open it instead");
        return result;
    }
    if (discovered.diagnostics.contains(
            DiagnosticCode::MultipleProjectFiles)) {
        // Two documents is a broken root, not an empty one: keep discovery's
        // exact message (it names both files) so the wizard can report it.
        result.diagnostics = discovered.diagnostics;
        return result;
    }
    // ProjectFileNotFound is the normal new-project state.
    result.root = root;
    result.ok = true;
    return result;
}

std::string first_project_error(const Diagnostics& diagnostics) {
    for (const Diagnostic& diagnostic : diagnostics.items) {
        if (diagnostic.severity == DiagnosticSeverity::Error) {
            return format_diagnostic(diagnostic);
        }
    }
    return {};
}

} // namespace krdbg::project
