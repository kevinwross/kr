#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "recent.h"
#include "settings_json.h"

// Host-side project actions for the startup screen and the project editor
// (docs/project-workflow-implementation.md §6). The surface draws the project
// picker, the recent rows and the wizard; the demo host forwards here; the
// platform folder picker stays in the host, so this module is display-free and
// unit-testable.
//
// Recent history lives in the *user* settings document, never in the project
// document and never in the project `.krdbg/settings.json`: it records where
// this user was, not how a checkout builds. It is at most five entries, most
// recent first, and identity is canonical path + target. `recent_entries` is
// the source of truth; `recent_projects` remains a derived legacy array of
// project roots for older readers.
//
// Only the interactive window records entries. ProjectHost defaults to
// read-only history: the host calls set_recent_writes_enabled(true) for the
// interactive window and leaves it off for headless, DAP, golden and test runs,
// so those never change the recents. Persistence is the caller's: store() writes
// the entries into the user document and the settings layer saves that document.
namespace krdbg::project {

// The legacy recent-project-root helper bound. New recents are bounded by
// kMaxRecentEntries (5) in recent.h; this older helper keeps its own small bound
// so a legacy document cannot grow without limit.
inline constexpr std::size_t kMaxRecentProjectRoots = 12;

// The canonical stored form of a path: absolute, lexically normalised, portable
// '/' separators, no trailing separator. An input that resolves to nothing (an
// empty string, or a filesystem error) returns an empty string. The original
// spelling is not preserved: a recent location is a location, and two spellings
// of it must compare equal.
std::string canonical_project_root(std::string_view path);

// True when `root` is a storable recent root: a canonical absolute path with no
// control character. The existence check is deliberately not part of this:
// history survives an unmounted drive, and the chooser marks the entry
// unavailable instead of silently dropping it.
bool is_storable_project_root(std::string_view root);

// Legacy helper: validates a list of project roots (absolute, canonicalised,
// deduplicated case-appropriately, order kept, trimmed to
// kMaxRecentProjectRoots). Used by the shim and by tests of the old shape.
std::vector<std::string> normalize_recent_project_roots(
    const std::vector<std::string>& roots);

// One startup-screen row for a legacy recent root. `available` means the folder
// still holds exactly one loadable project document; an unavailable entry keeps
// its root and leaf name so the chooser can still show where the project was.
struct RecentProjectEntry {
    std::string root;
    std::string name;              // project name, or the folder's leaf name
    std::vector<std::string> targets;  // enabled ids in canonical order
    bool available = false;

    bool operator==(const RecentProjectEntry&) const = default;
};

RecentProjectEntry describe_recent_project(std::string_view root);

// One OPEN PROJECT: discovery plus reading/parsing of the folder (or project
// file) and the recent-entry update that follows a successful open. A v1
// document returns `ok = true`, `legacy = true`, `legacy_project` populated and
// is not recorded until it has been converted and saved.
struct OpenProjectResult {
    bool ok = false;
    bool legacy = false;
    // True for a version-3 multi-target document: `multi_project` holds the
    // whole document and `project` is the resolved profile for the selected
    // target.
    bool multi_target = false;
    ProjectLocation location;
    Project project;
    MultiTargetProject multi_project;
    v1::Project legacy_project;
    Diagnostics diagnostics;
};

// The user-settings-backed recent store and the host actions around it. It owns
// no filesystem writes of its own: store() writes the history into the caller's
// user document, and the caller saves that document with the settings layer it
// already owns.
class ProjectHost {
public:
    // Replaces the entries from a loaded user document. `recent_entries` is the
    // source of truth; when it is empty the legacy `recent_projects` roots are
    // migrated (project kind, target inferred from the project document when
    // available, otherwise unresolved). A malformed stored list never fails a
    // load; the in-memory history is simply the valid subset. The file keeps its
    // bytes until the next settings save.
    void load(const SettingsDocument& user_document);
    // Writes the entries into a user settings document: `recent_entries` plus
    // the derived legacy `recent_project_roots` (project roots only). Only the
    // history fields are changed; the schema values are left alone, and a caller
    // must never pass the project document here.
    void store(SettingsDocument& user_document) const;

    // --- Recent-entry operations (docs §6.1/§6.2) -------------------------

    // Ordered entries, most recent first, at most five.
    [[nodiscard]] const std::vector<RecentEntry>& recent_entries() const {
        return entries_;
    }
    // The entries compatible with a model: all entries for an empty target
    // (krdbg_demo), exact-target entries for a model-specific executable.
    // Unresolved entries (empty target) are never compatible with a locked model.
    [[nodiscard]] std::vector<RecentEntry> recent_entries_for(
        std::string_view target) const;
    // The newest entry compatible with `target` (empty = any). Null when none.
    // The caller must not silently fall back when this entry's file is missing:
    // show Locate/Remove instead.
    [[nodiscard]] const RecentEntry* newest_compatible(
        std::string_view target) const;

    // Records/promotes an entry. `target` may be empty for project/image paths
    // whose extension names the target; a source needs its target. Returns false
    // (with `error`) when history is read-only, the path is not storable, the
    // target is unknown or the path's extension disagrees with the target.
    // Does not persist: the caller stores and saves the user document.
    bool record_recent(RecentEntryKind kind, std::string_view path,
                       std::string_view target, std::string* error = nullptr);
    bool record_recent(RecentEntry entry, std::string* error = nullptr);

    // Forgets the entry with identity canonical path + target (an empty target
    // matches only an unresolved entry). Returns true when one was removed.
    bool forget_recent(std::string_view path, std::string_view target,
                       std::string* error = nullptr);

    // Locate: replaces the path of the entry with identity `old_path`+`target`
    // after validating the replacement's target extension. The recency position
    // is kept. On failure entries are unchanged and `error` names the mismatch.
    bool relocate_recent(std::string_view old_path, std::string_view target,
                         std::string_view new_path,
                         std::string* error = nullptr);

    // After a successful legacy conversion: forgets project entries that pointed
    // at the legacy root/file (or its root) and records the new project file
    // with the chosen target at the front. A no-op (false) when writes are off.
    bool record_conversion(std::string_view legacy_path,
                           std::string_view new_path, std::string_view target,
                           std::string* error = nullptr);

    [[nodiscard]] bool contains_recent(std::string_view path,
                                       std::string_view target) const;

    // Interactive hosts enable this; headless, DAP, golden and test runs leave it
    // off so they never mutate recents. Default: off.
    void set_recent_writes_enabled(bool enabled) { recent_writes_ = enabled; }
    [[nodiscard]] bool recent_writes_enabled() const { return recent_writes_; }

    // --- Legacy project-root shims -----------------------------------------

    // The project roots derived from project entries in order (parent folder of
    // a project document; the path itself for an unresolved migrated root).
    std::vector<std::string> recent_roots() const;
    std::vector<RecentProjectEntry> recent_projects() const;

    // OPEN PROJECT: discovers the root's project file, loads and validates it
    // (fully against `catalog` when supplied), and records the project only when
    // the load succeeded and history writes are enabled. The caller has already
    // run the folder picker; an empty path is an error, and cancellation is the
    // caller's separate refusal case.
    //
    // A version-3 document is resolved for one profile: `target` (required when
    // non-empty: it must be profiled), else `catalog->target` when that target
    // is profiled, else the first profile in canonical order. A supplied
    // `catalog` must be for the selected target. `result.project` is the
    // resolved single-target view and `result.multi_project` the whole document;
    // the recents entry is recorded for the selected target.
    OpenProjectResult open(std::string_view folder_or_file,
                           const TargetCatalog* catalog = nullptr,
                           std::string_view target = {});

    // Legacy shims over project entries. `record(root)` discovers the project
    // file in the existing folder, infers its target when possible and records
    // it; `forget(root)` removes project entries pointing at that root or its
    // file. Both respect the writes-enabled flag.
    bool record(std::string_view root);
    bool forget(std::string_view root);
    bool contains(std::string_view root) const;

private:
    bool record_entry(RecentEntry entry, std::string* error);
    bool entries_refer_to_root(std::string_view canonical_root,
                               const RecentEntry& entry) const;

    std::vector<RecentEntry> entries_;
    bool recent_writes_ = false;
};

// The New Project wizard's folder step: the selected folder must be an existing
// directory with no project document yet. A folder that already holds one gets a
// Conflict diagnostic (the wizard offers to open it instead), and a folder with
// several project files keeps its MultipleProjectFiles diagnostic. Writability is
// not guessed here: save_project_file() reports UnwritableFile at create time.
struct NewProjectFolderResult {
    bool ok = false;
    std::string root;
    Diagnostics diagnostics;
};

NewProjectFolderResult validate_new_project_folder(std::string_view folder);

// The first error diagnostic as "field: message", or empty when none exists.
// The host error channel takes one line; this is the one it shows.
std::string first_project_error(const Diagnostics& diagnostics);

} // namespace krdbg::project
