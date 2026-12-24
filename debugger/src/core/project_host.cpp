#include "project_host.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace krdbg {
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

#if defined(_WIN32)
char lower_ascii(char ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return static_cast<char>(ch - 'A' + 'a');
    }
    return ch;
}

std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = lower_ascii(ch);
    }
    return out;
}
#endif

// The comparison key for two recent paths. Windows compares paths without case,
// everywhere else with it; the stored spelling is always the first one recorded.
std::string path_key(std::string_view path) {
#if defined(_WIN32)
    return ascii_lower(path);
#else
    return std::string(path);
#endif
}

bool same_path(std::string_view left, std::string_view right) {
    return path_key(left) == path_key(right);
}

bool ends_with_ignore_case(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) {
        return false;
    }
    return path_key(text.substr(text.size() - suffix.size())) ==
           path_key(suffix);
}

std::string leaf_name(std::string_view path) {
    const std::string leaf = fs::path(std::string(path)).filename().generic_string();
    return leaf.empty() ? std::string(path) : leaf;
}

// Target named by an image extension (`.kr32`, `.kr216`, `.kr232`). Longest
// first so `.kr232` can never be read as something else.
std::string_view image_target_for(std::string_view path) {
    for (const char* target : {"kr232", "kr216", "kr32"}) {
        const std::string suffix = std::string(".") + target;
        if (ends_with_ignore_case(path, suffix)) {
            return target;
        }
    }
    return {};
}

} // namespace

// ---------------------------------------------------------------------------
// Recent-entry helpers (recent.h)
// ---------------------------------------------------------------------------

const char* recent_kind_name(RecentEntryKind kind) {
    switch (kind) {
    case RecentEntryKind::Project: return "project";
    case RecentEntryKind::Source: return "source";
    case RecentEntryKind::Image: return "image";
    }
    return "project";
}

bool parse_recent_kind(std::string_view text, RecentEntryKind& kind) {
    if (text == "project") {
        kind = RecentEntryKind::Project;
        return true;
    }
    if (text == "source") {
        kind = RecentEntryKind::Source;
        return true;
    }
    if (text == "image") {
        kind = RecentEntryKind::Image;
        return true;
    }
    return false;
}

std::string canonical_recent_path(std::string_view path) {
    if (path.empty()) {
        return {};
    }
    std::error_code error;
    fs::path absolute = fs::path(std::string(path));
#if defined(_WIN32)
    absolute = fs::absolute(absolute, error);
    if (error) {
        return {};
    }
#else
    // A drive-qualified spelling ("C:/...") is already absolute in the portable
    // form project::is_absolute_path accepts, but POSIX std::filesystem does not
    // treat it as absolute and fs::absolute would prepend the working directory.
    // Only resolve genuinely relative inputs.
    if (!project::is_absolute_path(path)) {
        absolute = fs::absolute(absolute, error);
        if (error) {
            return {};
        }
    }
#endif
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

bool is_storable_recent_path(std::string_view canonical_path) {
    return !canonical_path.empty() && project::is_absolute_path(canonical_path) &&
           !has_control_char(canonical_path);
}

std::string recent_project_root(std::string_view path) {
    const std::string name = leaf_name(path);
    if (project::is_project_file_name(name)) {
        const fs::path parent = fs::path(std::string(path)).parent_path();
        return parent.empty() ? std::string(path) : parent.generic_string();
    }
    return std::string(path);
}

RecentEntryKind infer_recent_kind(std::string_view path) {
    const std::string name = leaf_name(path);
    if (!project::target_for_project_extension(name).empty() ||
        project::is_legacy_project_file_name(name)) {
        return RecentEntryKind::Project;
    }
    if (!image_target_for(name).empty()) {
        return RecentEntryKind::Image;
    }
    return RecentEntryKind::Source;
}

std::string_view infer_recent_target(std::string_view path) {
    const std::string name = leaf_name(path);
    const std::string_view project_target =
        project::target_for_project_extension(name);
    if (!project_target.empty()) {
        return project_target;
    }
    return image_target_for(name);
}

bool recent_entry_compatible(const RecentEntry& entry,
                             std::string_view active_target) {
    if (active_target.empty()) {
        return true;
    }
    if (entry.target.empty()) {
        return false;
    }
    return entry.target == active_target;
}

bool recent_entry_matches_target(const RecentEntry& entry,
                                 std::string_view target) {
    if (target.empty()) {
        return true;
    }
    return entry.target == target;
}

bool same_recent_identity(std::string_view left_path, std::string_view left_target,
                          std::string_view right_path,
                          std::string_view right_target) {
    const std::string left = canonical_recent_path(left_path);
    const std::string right = canonical_recent_path(right_path);
    if (left.empty() || right.empty()) {
        return left_path == right_path && left_target == right_target;
    }
    return same_path(left, right) && left_target == right_target;
}

std::vector<RecentEntry> normalize_recent_entries(
    const std::vector<RecentEntry>& entries) {
    std::vector<RecentEntry> normalized;
    normalized.reserve(std::min(entries.size(), kMaxRecentEntries));
    for (const RecentEntry& raw : entries) {
        // A stored relative path would resolve against the reader's working
        // directory, so it cannot name the same recent location on two runs;
        // drop it rather than silently retargeting history.
        if (!project::is_absolute_path(raw.path)) {
            continue;
        }
        RecentEntry entry = raw;
        entry.path = canonical_recent_path(raw.path);
        if (!is_storable_recent_path(entry.path)) {
            continue;
        }
        if (entry.target.empty()) {
            entry.target = std::string(infer_recent_target(entry.path));
        }
        if (!entry.target.empty() && !project::is_target_id(entry.target)) {
            continue;
        }
        const bool duplicate =
            std::any_of(normalized.begin(), normalized.end(),
                        [&entry](const RecentEntry& kept) {
                            return same_recent_identity(kept.path, kept.target,
                                                        entry.path, entry.target);
                        });
        if (duplicate) {
            continue;
        }
        normalized.push_back(std::move(entry));
        if (normalized.size() == kMaxRecentEntries) {
            break;
        }
    }
    return normalized;
}

bool record_recent_entry(std::vector<RecentEntry>& entries, RecentEntry entry,
                         std::string* error) {
    const auto fail = [&error](std::string message) {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return false;
    };
    if (!project::is_absolute_path(entry.path)) {
        return fail("a recent entry needs an absolute path without control "
                    "characters");
    }
    const std::string canonical = canonical_recent_path(entry.path);
    if (!is_storable_recent_path(canonical)) {
        return fail("a recent entry needs an absolute path without control "
                    "characters");
    }
    entry.path = canonical;
    if (entry.target.empty()) {
        entry.target = std::string(infer_recent_target(canonical));
    }
    if (!entry.target.empty() && !project::is_target_id(entry.target)) {
        return fail("unknown target \"" + entry.target + "\" for a recent entry");
    }
    const std::string name = leaf_name(canonical);
    if (entry.kind == RecentEntryKind::Project) {
        const std::string_view extension_target =
            project::target_for_project_extension(name);
        if (!extension_target.empty()) {
            if (!entry.target.empty() && extension_target != entry.target) {
                return fail("project file \"" + name + "\" belongs to target \"" +
                            std::string(extension_target) + "\", not \"" +
                            entry.target + "\"");
            }
            entry.target = std::string(extension_target);
        } else if (project::is_legacy_project_file_name(name)) {
            if (entry.target.empty()) {
                return fail("legacy project file \"" + name +
                            "\" needs its chosen target");
            }
        } else {
            return fail("a project recent entry must name a .kr32proj, "
                        ".kr216proj, .kr232proj (or legacy .krproj) file");
        }
    } else if (entry.kind == RecentEntryKind::Image) {
        const std::string_view image_target = image_target_for(name);
        if (image_target.empty()) {
            return fail("an image recent entry must name a .kr32, .kr216 or "
                        ".kr232 image");
        }
        if (!entry.target.empty() && image_target != entry.target) {
            return fail("image \"" + name + "\" belongs to target \"" +
                        std::string(image_target) + "\", not \"" + entry.target +
                        "\"");
        }
        entry.target = std::string(image_target);
    } else if (entry.target.empty()) {
        return fail("a source recent entry needs the target it was built for");
    }

    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&entry](const RecentEntry& kept) {
                                     return same_recent_identity(
                                         kept.path, kept.target, entry.path,
                                         entry.target);
                                 }),
                  entries.end());
    entries.insert(entries.begin(), std::move(entry));
    if (entries.size() > kMaxRecentEntries) {
        entries.resize(kMaxRecentEntries);
    }
    return true;
}

bool forget_recent_entry(std::vector<RecentEntry>& entries,
                         std::string_view path, std::string_view target) {
    const std::string canonical = canonical_recent_path(path);
    if (canonical.empty()) {
        return false;
    }
    const std::size_t before = entries.size();
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&canonical, target](const RecentEntry& kept) {
                                     return same_recent_identity(
                                         kept.path, kept.target, canonical,
                                         target);
                                 }),
                  entries.end());
    return entries.size() != before;
}

bool relocate_recent_entry(std::vector<RecentEntry>& entries,
                           std::string_view old_path, std::string_view target,
                           std::string_view new_path, std::string* error) {
    const auto fail = [&error](std::string message) {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return false;
    };
    const std::string old_canonical = canonical_recent_path(old_path);
    if (old_canonical.empty()) {
        return fail("the old recent path is empty or cannot be resolved");
    }
    const auto found = std::find_if(
        entries.begin(), entries.end(),
        [&old_canonical, target](const RecentEntry& kept) {
            return same_recent_identity(kept.path, kept.target, old_canonical,
                                        target);
        });
    if (found == entries.end()) {
        return fail("no recent entry matches \"" + old_canonical + "\" for target \"" +
                    std::string(target) + "\"");
    }
    RecentEntry replacement = *found;
    if (!project::is_absolute_path(new_path)) {
        return fail("the replacement path must be an absolute path without "
                    "control characters");
    }
    const std::string new_canonical = canonical_recent_path(new_path);
    if (!is_storable_recent_path(new_canonical)) {
        return fail("the replacement path must be an absolute path without "
                    "control characters");
    }
    const std::string name = leaf_name(new_canonical);
    if (replacement.kind == RecentEntryKind::Project) {
        const std::string_view extension_target =
            project::target_for_project_extension(name);
        if (extension_target.empty()) {
            return fail("the replacement project file \"" + name +
                        "\" must end in .kr32proj, .kr216proj or .kr232proj");
        }
        if (!replacement.target.empty() && replacement.target != extension_target) {
            return fail("the replacement file belongs to target \"" +
                        std::string(extension_target) + "\", but this entry is "
                        "for target \"" + replacement.target + "\"");
        }
        replacement.target = std::string(extension_target);
    } else if (replacement.kind == RecentEntryKind::Image) {
        const std::string_view image_target = image_target_for(name);
        if (image_target.empty()) {
            return fail("the replacement image \"" + name +
                        "\" must end in .kr32, .kr216 or .kr232");
        }
        if (!replacement.target.empty() && replacement.target != image_target) {
            return fail("the replacement image belongs to target \"" +
                        std::string(image_target) + "\", but this entry is for "
                        "target \"" + replacement.target + "\"");
        }
        replacement.target = std::string(image_target);
    }
    replacement.path = new_canonical;
    *found = std::move(replacement);
    return true;
}

const RecentEntry* newest_compatible_recent(
    const std::vector<RecentEntry>& entries, std::string_view active_target) {
    for (const RecentEntry& entry : entries) {
        if (recent_entry_compatible(entry, active_target)) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace krdbg

namespace krdbg::project {
namespace {

// Infers the target of a project document: the extension first, then the
// document itself (a v2 target, or the only target of a legacy v1 document).
std::string infer_target_for_project_file(const std::string& file) {
    const std::string name = leaf_name(file);
    const std::string_view extension_target =
        target_for_project_extension(name);
    if (!extension_target.empty()) {
        return std::string(extension_target);
    }
    const LoadResult loaded = load_project(file);
    if (loaded.multi_target) {
        // A multi-target document's target is a choice, not an inference: only
        // a one-profile document names a single target.
        const std::vector<std::string> profiles =
            target_profile_ids(loaded.multi_project);
        return profiles.size() == 1 ? profiles[0] : std::string();
    }
    if (!loaded.ok) {
        return {};
    }
    if (loaded.legacy) {
        const std::vector<std::string> choices =
            legacy_target_choices(loaded.legacy_project);
        return choices.size() == 1 ? choices[0] : std::string();
    }
    return loaded.project.target;
}

} // namespace

// ---------------------------------------------------------------------------
// Legacy root helpers and descriptions
// ---------------------------------------------------------------------------

std::string canonical_project_root(std::string_view path) {
    return canonical_recent_path(path);
}

bool is_storable_project_root(std::string_view root) {
    return is_storable_recent_path(root);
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
                            return same_path(kept, root);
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
    if (loaded.multi_target) {
        entry.available = true;
        entry.name = resolve_name(loaded.multi_project, loaded.location.root);
        entry.targets = target_profile_ids(loaded.multi_project);
        return entry;
    }
    if (!loaded.ok) {
        return entry;
    }
    entry.available = true;
    entry.name = resolve_name(loaded.project, loaded.location.root);
    if (loaded.legacy) {
        entry.targets = legacy_target_choices(loaded.legacy_project);
    } else if (!loaded.project.target.empty()) {
        entry.targets.push_back(loaded.project.target);
    }
    return entry;
}

// ---------------------------------------------------------------------------
// ProjectHost: persistence into the user settings document
// ---------------------------------------------------------------------------

void ProjectHost::load(const SettingsDocument& user_document) {
    std::vector<RecentEntry> raw = user_document.recent_entries;
    if (raw.empty() && !user_document.recent_project_roots.empty()) {
        // Legacy documents carry project roots only; convert them to project
        // entries. The target is inferred from the document when available and
        // stays unresolved otherwise (until conversion or Locate).
        for (const std::string& root : user_document.recent_project_roots) {
            raw.push_back(RecentEntry{RecentEntryKind::Project, root, {}});
        }
    }
    std::vector<RecentEntry> migrated;
    migrated.reserve(raw.size());
    for (RecentEntry entry : raw) {
        if (!project::is_absolute_path(entry.path)) {
            continue;
        }
        entry.path = canonical_recent_path(entry.path);
        if (!is_storable_recent_path(entry.path)) {
            continue;
        }
        if (entry.kind == RecentEntryKind::Project) {
            std::error_code code;
            if (fs::is_directory(fs::path(entry.path), code) && !code) {
                // A legacy root entry: store the project document when one is
                // found, so the new identity is the file + target.
                const DiscoveryResult discovered = discover_project(entry.path);
                if (discovered.ok) {
                    entry.path = discovered.location.file;
                }
            }
            if (entry.target.empty()) {
                entry.target = std::string(infer_recent_target(entry.path));
                if (entry.target.empty()) {
                    entry.target = infer_target_for_project_file(entry.path);
                }
            }
        } else if (entry.target.empty()) {
            entry.target = std::string(infer_recent_target(entry.path));
        }
        migrated.push_back(std::move(entry));
    }
    entries_ = normalize_recent_entries(migrated);
}

void ProjectHost::store(SettingsDocument& user_document) const {
    user_document.recent_entries = entries_;
    std::vector<std::string> roots;
    for (const RecentEntry& entry : entries_) {
        if (entry.kind != RecentEntryKind::Project) {
            continue;
        }
        const std::string root = recent_project_root(entry.path);
        if (root.empty()) {
            continue;
        }
        const bool duplicate =
            std::any_of(roots.begin(), roots.end(), [&root](const std::string& kept) {
                return same_path(kept, root);
            });
        if (!duplicate) {
            roots.push_back(root);
        }
    }
    user_document.recent_project_roots = std::move(roots);
}

// ---------------------------------------------------------------------------
// ProjectHost: recent-entry operations
// ---------------------------------------------------------------------------

std::vector<RecentEntry> ProjectHost::recent_entries_for(
    std::string_view target) const {
    std::vector<RecentEntry> result;
    for (const RecentEntry& entry : entries_) {
        if (recent_entry_compatible(entry, target)) {
            result.push_back(entry);
        }
    }
    return result;
}

const RecentEntry* ProjectHost::newest_compatible(
    std::string_view target) const {
    return newest_compatible_recent(entries_, target);
}

bool ProjectHost::record_entry(RecentEntry entry, std::string* error) {
    std::vector<RecentEntry> candidate = entries_;
    if (!record_recent_entry(candidate, std::move(entry), error)) {
        return false;
    }
    entries_ = std::move(candidate);
    return true;
}

bool ProjectHost::record_recent(RecentEntryKind kind, std::string_view path,
                                std::string_view target, std::string* error) {
    if (!recent_writes_) {
        if (error != nullptr) {
            *error = "recent history is read-only in this host";
        }
        return false;
    }
    return record_entry(
        RecentEntry{kind, std::string(path), std::string(target)}, error);
}

bool ProjectHost::record_recent(RecentEntry entry, std::string* error) {
    if (!recent_writes_) {
        if (error != nullptr) {
            *error = "recent history is read-only in this host";
        }
        return false;
    }
    return record_entry(std::move(entry), error);
}

bool ProjectHost::forget_recent(std::string_view path, std::string_view target,
                                std::string* error) {
    if (!recent_writes_) {
        if (error != nullptr) {
            *error = "recent history is read-only in this host";
        }
        return false;
    }
    const std::string canonical = canonical_recent_path(path);
    if (canonical.empty()) {
        if (error != nullptr) {
            *error = "the recent path is empty or cannot be resolved";
        }
        return false;
    }
    if (!forget_recent_entry(entries_, canonical, target)) {
        if (error != nullptr) {
            *error = "no recent entry matches \"" + canonical + "\" for target \"" +
                     std::string(target) + "\"";
        }
        return false;
    }
    return true;
}

bool ProjectHost::relocate_recent(std::string_view old_path,
                                  std::string_view target,
                                  std::string_view new_path,
                                  std::string* error) {
    if (!recent_writes_) {
        if (error != nullptr) {
            *error = "recent history is read-only in this host";
        }
        return false;
    }
    const std::string old_canonical = canonical_recent_path(old_path);
    if (old_canonical.empty()) {
        if (error != nullptr) {
            *error = "the old recent path is empty or cannot be resolved";
        }
        return false;
    }
    std::vector<RecentEntry> candidate = entries_;
    if (!relocate_recent_entry(candidate, old_canonical, target, new_path,
                               error)) {
        return false;
    }
    entries_ = std::move(candidate);
    return true;
}

bool ProjectHost::record_conversion(std::string_view legacy_path,
                                    std::string_view new_path,
                                    std::string_view target, std::string* error) {
    if (!recent_writes_) {
        if (error != nullptr) {
            *error = "recent history is read-only in this host";
        }
        return false;
    }
    const std::string legacy_canonical = canonical_recent_path(legacy_path);
    const std::string legacy_root = recent_project_root(legacy_canonical);
    // Work on a copy so a refused new path leaves the history untouched.
    std::vector<RecentEntry> candidate = entries_;
    if (!legacy_canonical.empty()) {
        candidate.erase(
            std::remove_if(candidate.begin(), candidate.end(),
                           [&legacy_canonical, &legacy_root](
                               const RecentEntry& entry) {
                               if (entry.kind != RecentEntryKind::Project) {
                                   return false;
                               }
                               const std::string canonical =
                                   canonical_recent_path(entry.path);
                               return same_path(canonical, legacy_canonical) ||
                                      same_path(recent_project_root(canonical),
                                                legacy_root);
                           }),
            candidate.end());
    }
    if (!record_recent_entry(
            candidate,
            RecentEntry{RecentEntryKind::Project, std::string(new_path),
                        std::string(target)},
            error)) {
        return false;
    }
    entries_ = std::move(candidate);
    return true;
}

bool ProjectHost::contains_recent(std::string_view path,
                                  std::string_view target) const {
    const std::string canonical = canonical_recent_path(path);
    if (canonical.empty()) {
        return false;
    }
    return std::any_of(entries_.begin(), entries_.end(),
                       [&canonical, target](const RecentEntry& entry) {
                           return same_recent_identity(entry.path, entry.target,
                                                       canonical, target);
                       });
}

// ---------------------------------------------------------------------------
// ProjectHost: legacy project-root shims
// ---------------------------------------------------------------------------

std::vector<std::string> ProjectHost::recent_roots() const {
    std::vector<std::string> roots;
    for (const RecentEntry& entry : entries_) {
        if (entry.kind != RecentEntryKind::Project) {
            continue;
        }
        const std::string root = recent_project_root(entry.path);
        if (root.empty()) {
            continue;
        }
        const bool duplicate =
            std::any_of(roots.begin(), roots.end(), [&root](const std::string& kept) {
                return same_path(kept, root);
            });
        if (!duplicate) {
            roots.push_back(root);
        }
    }
    return roots;
}

std::vector<RecentProjectEntry> ProjectHost::recent_projects() const {
    std::vector<RecentProjectEntry> entries;
    for (const std::string& root : recent_roots()) {
        entries.push_back(describe_recent_project(root));
    }
    return entries;
}

OpenProjectResult ProjectHost::open(std::string_view folder_or_file,
                                    const TargetCatalog* catalog,
                                    std::string_view target) {
    OpenProjectResult result;
    if (folder_or_file.empty()) {
        result.diagnostics.add_error(DiagnosticCode::RootNotFound, "",
                                     "the project folder must not be empty");
        return result;
    }
    LoadResult probe = load_project(folder_or_file, nullptr);
    if (probe.legacy) {
        // A legacy v1 document never needs a target catalog; return it read-only
        // for the migration prompt exactly as before.
        result.diagnostics = std::move(probe.diagnostics);
        result.location = probe.location;
        result.legacy = true;
        result.legacy_project = std::move(probe.legacy_project);
        result.ok = true;
        return result;
    }
    if (probe.multi_target) {
        std::string chosen;
        std::string choice_error;
        if (!target.empty()) {
            chosen = choose_target_profile(probe.multi_project, target, {},
                                           &choice_error);
        } else if (catalog != nullptr &&
                   has_target_profile(probe.multi_project, catalog->target)) {
            chosen = catalog->target;
        } else {
            chosen = choose_target_profile(probe.multi_project, {}, {},
                                           &choice_error);
        }
        if (chosen.empty()) {
            result.diagnostics = std::move(probe.diagnostics);
            result.diagnostics.add_error(
                DiagnosticCode::InvalidTarget, "target",
                choice_error.empty()
                    ? "the multi-target project has no selectable target"
                    : choice_error);
            result.location = probe.location;
            result.multi_target = true;
            result.multi_project = std::move(probe.multi_project);
            return result;
        }
        if (catalog != nullptr && catalog->target != chosen) {
            result.diagnostics.add_error(
                DiagnosticCode::TargetMismatch, "target",
                "the supplied catalog is for target \"" + catalog->target +
                    "\", not the selected \"" + chosen + "\"");
            result.location = probe.location;
            return result;
        }
        LoadResult loaded = load_project(folder_or_file, catalog, chosen);
        result.diagnostics = std::move(loaded.diagnostics);
        result.location = loaded.location;
        result.multi_target = true;
        result.multi_project = std::move(loaded.multi_project);
        if (!loaded.ok) {
            return result;
        }
        result.project = std::move(loaded.project);
        result.ok = true;
        if (!result.legacy && recent_writes_) {
            record_entry(RecentEntry{RecentEntryKind::Project,
                                     result.location.file,
                                     result.project.target},
                         nullptr);
        }
        return result;
    }
    LoadResult loaded = load_project(folder_or_file, catalog,
                                     target.empty() ? std::string_view{}
                                                    : target);
    result.diagnostics = std::move(loaded.diagnostics);
    result.location = loaded.location;
    result.legacy = loaded.legacy;
    result.multi_target = loaded.multi_target;
    if (!loaded.ok) {
        return result;
    }
    result.project = std::move(loaded.project);
    result.multi_project = std::move(loaded.multi_project);
    result.legacy_project = std::move(loaded.legacy_project);
    result.ok = true;
    // History only follows a project that opened for editing; a legacy document
    // is recorded when it is converted and saved, not before. A failed discovery
    // or validation leaves recents exactly as they were.
    if (!result.legacy && recent_writes_) {
        record_entry(RecentEntry{RecentEntryKind::Project, result.location.file,
                                 result.project.target},
                     nullptr);
    }
    return result;
}

bool ProjectHost::record(std::string_view root) {
    if (!recent_writes_) {
        return false;
    }
    const std::string canonical = canonical_project_root(root);
    if (!is_storable_project_root(canonical)) {
        return false;
    }
    std::error_code error;
    if (!fs::is_directory(fs::path(canonical), error) || error) {
        return false;
    }
    // A root entry may exist from a migrated history or from an earlier record
    // made before the project document was written; recording the root again
    // promotes the current project document and drops the stale root entry.
    std::vector<RecentEntry> candidate = entries_;
    candidate.erase(std::remove_if(candidate.begin(), candidate.end(),
                                   [&canonical, this](const RecentEntry& entry) {
                                       return entries_refer_to_root(canonical,
                                                                    entry);
                                   }),
                    candidate.end());
    const DiscoveryResult discovered = discover_project(canonical);
    if (discovered.ok) {
        const std::string entry_path = discovered.location.file;
        const std::string target = infer_target_for_project_file(entry_path);
        if (!record_recent_entry(
                candidate,
                RecentEntry{RecentEntryKind::Project, entry_path, target},
                nullptr)) {
            return false;
        }
        entries_ = std::move(candidate);
        return true;
    }
    // An existing folder with no project document yet stays a legacy root entry
    // with an unresolved target: the root-based record() API predates the
    // project-file identity, and the New Project flow may record the folder
    // before its document exists. Load/record resolve it to the document later.
    candidate.insert(candidate.begin(),
                     RecentEntry{RecentEntryKind::Project, canonical, {}});
    if (candidate.size() > kMaxRecentEntries) {
        candidate.resize(kMaxRecentEntries);
    }
    entries_ = std::move(candidate);
    return true;
}

bool ProjectHost::entries_refer_to_root(std::string_view canonical_root,
                                        const RecentEntry& entry) const {
    if (entry.kind != RecentEntryKind::Project) {
        return false;
    }
    const std::string canonical = canonical_recent_path(entry.path);
    return same_path(canonical, canonical_root) ||
           same_path(recent_project_root(canonical), canonical_root);
}

bool ProjectHost::forget(std::string_view root) {
    if (!recent_writes_) {
        return false;
    }
    const std::string canonical = canonical_project_root(root);
    if (canonical.empty()) {
        return false;
    }
    const std::size_t before = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&canonical, this](const RecentEntry& entry) {
                                      return entries_refer_to_root(canonical,
                                                                   entry);
                                  }),
                   entries_.end());
    return entries_.size() != before;
}

bool ProjectHost::contains(std::string_view root) const {
    const std::string canonical = canonical_project_root(root);
    if (canonical.empty()) {
        return false;
    }
    return std::any_of(entries_.begin(), entries_.end(),
                       [&canonical, this](const RecentEntry& entry) {
                           return entries_refer_to_root(canonical, entry);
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
