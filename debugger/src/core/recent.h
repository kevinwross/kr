#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Recent-entry history (docs/project-workflow-implementation.md §6). The user
// settings document stores at most five entries, most recent first; identity is
// canonical path + target, and `kind` (project, source or image) is recorded for
// display. The helpers here are pure (no filesystem access) so the settings
// layer, the host and the tests agree on normalization, identity and compatibility.
//
// This header lives beside the settings/project-host core rather than in the
// public include tree because only the host and the settings layer own recents;
// the surface reaches them through IHostServices/ProjectHost.
namespace krdbg {

enum class RecentEntryKind { Project, Source, Image };

inline constexpr std::size_t kMaxRecentEntries = 5;

// "project", "source" or "image"; "project" for an unknown value.
const char* recent_kind_name(RecentEntryKind kind);
bool parse_recent_kind(std::string_view text, RecentEntryKind& kind);

// One recent row. `path` is the stored path; use canonical_recent_path() before
// storing or comparing. `target` is a target id ("kr32"/"kr216"/"kr232") or
// empty when it could not be resolved yet (legacy migrated roots before
// conversion). A project path is the project document, not its folder.
struct RecentEntry {
    RecentEntryKind kind = RecentEntryKind::Project;
    std::string path;
    std::string target;

    bool operator==(const RecentEntry&) const = default;
};

// Absolute, lexically normalized, portable ("/") form of a recent path with no
// trailing separator; empty for empty input or a filesystem error. The spelling
// is the caller's (a missing file is still a valid location to show).
std::string canonical_recent_path(std::string_view path);
// True when a canonical path is storable: non-empty, absolute, no control char.
bool is_storable_recent_path(std::string_view canonical_path);

// The canonical path of a project root: a project entry stores the document,
// while the legacy `recent_projects` shim stores the root folder.
std::string recent_project_root(std::string_view path);

// Infers the kind from the file extension: a target project extension ->
// Project, a target image extension (`.kr32`/`.kr216`/`.kr232`) -> Image,
// anything else -> Source. Used when a legacy entry or a caller does not state
// the kind; also used to infer a project/image entry's target.
RecentEntryKind infer_recent_kind(std::string_view path);
// The target id named by a project/image file's extension, or empty.
std::string_view infer_recent_target(std::string_view path);

// True when `target` (empty = model-agnostic demo) can open an entry. An entry
// with an unresolved (empty) target is only compatible with the model-agnostic
// demo; a model-specific executable never silently builds for a fallback target.
bool recent_entry_compatible(const RecentEntry& entry,
                             std::string_view active_target);
// True when the entry belongs to `target`; empty `target` matches any entry.
bool recent_entry_matches_target(const RecentEntry& entry,
                                 std::string_view target);

// Identity is canonical path + target (case-appropriate for the platform).
bool same_recent_identity(std::string_view left_path, std::string_view left_target,
                          std::string_view right_path, std::string_view right_target);

// Validates, canonicalizes, deduplicates by canonical path+target, keeps order
// and trims to kMaxRecentEntries. Entries with an empty/invalid path are
// dropped; a stale target that is not a known id is dropped (an empty target is
// kept as unresolved). Missing files are kept: history survives an unmounted
// drive and the Home screen marks them. Idempotent.
std::vector<RecentEntry> normalize_recent_entries(
    const std::vector<RecentEntry>& entries);

// Adds/promotes an entry at the front (dedup on canonical path+target) and
// trims to five. `entry.path` must be storable; `entry.kind` is used as given
// and `entry.target` may be empty only when it cannot be inferred. Returns false
// and leaves `entries` untouched on an invalid path/target. Does not persist.
bool record_recent_entry(std::vector<RecentEntry>& entries,
                         RecentEntry entry, std::string* error = nullptr);

// Forgets the entry with this canonical path+target. Returns true when one was
// removed; empty `target` is treated as unresolved, matching only an entry with
// an empty target.
bool forget_recent_entry(std::vector<RecentEntry>& entries, std::string_view path,
                         std::string_view target);

// Locate/Relocate: replaces the path of the entry with identity old_path+target.
// The replacement is canonicalized and validated: a project entry must keep the
// recorded target (its extension identifies the same target; an unresolved
// entry gains the extension's target), an image entry keeps/updates its target
// from the image extension, and a source entry keeps its recorded target. On any
// failure `entries` is unchanged and `error` names the mismatch.
bool relocate_recent_entry(std::vector<RecentEntry>& entries,
                           std::string_view old_path, std::string_view target,
                           std::string_view new_path, std::string* error = nullptr);

// The first entry compatible with `active_target` (empty = any), or null.
const RecentEntry* newest_compatible_recent(const std::vector<RecentEntry>& entries,
                                            std::string_view active_target);

} // namespace krdbg
