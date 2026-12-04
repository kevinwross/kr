#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/project.h"
#include "settings_json.h"

// Host-side project actions for the startup screen (docs/project-manager-plan.md
// §5.1, Phase 2A). The surface draws OPEN PROJECT / NEW PROJECT and the recent
// project list in Phase 2B and calls the demo host, which forwards here; the
// platform folder picker stays in the host (platform::open_folder_dialog), so
// this module is display-free and unit-testable.
//
// The recent project roots live in the *user* settings document, never in
// `project.krproj` and never in the project `.krdbg/settings.json`: they record
// where this user was, not how a checkout builds. The list is most-recent-first,
// deduplicated, and bounded by kMaxRecentProjectRoots.
namespace krdbg::project {

// The most project roots the user document keeps. The startup chooser only has a
// handful of rows, but history outliving the visible rows keeps earlier projects
// reachable after a few opens; the bound keeps one document from growing without
// limit.
inline constexpr std::size_t kMaxRecentProjectRoots = 12;

// The canonical stored form of a project folder: absolute, lexically normalised,
// portable '/' separators, no trailing separator. An input that resolves to
// nothing (an empty string, or a filesystem error) returns an empty string. The
// original spelling is not preserved: a recent root is a location, and two
// spellings of it must compare equal.
std::string canonical_project_root(std::string_view path);

// True when `root` is a storable recent root: a canonical absolute path with no
// control character. The existence check is deliberately not part of this:
// history survives an unmounted drive, and the chooser marks the entry
// unavailable instead of silently dropping it.
bool is_storable_project_root(std::string_view root);

// Validates a stored history: each entry must already be absolute (a relative
// entry depends on the reader's working directory, so it cannot be compared
// portably), then it is canonicalised, invalid entries are dropped, duplicates
// are removed case-appropriately for the platform, order is kept and the list is
// trimmed to kMaxRecentProjectRoots. Idempotent.
std::vector<std::string> normalize_recent_project_roots(
    const std::vector<std::string>& roots);

// One startup-screen row for a recent root. `available` means the folder still
// holds exactly one loadable project document; an unavailable entry keeps its
// root and leaf name so the chooser can still show where the project was.
struct RecentProjectEntry {
    std::string root;
    std::string name;              // project name, or the folder's leaf name
    std::vector<std::string> targets;  // enabled ids in canonical order
    bool available = false;

    bool operator==(const RecentProjectEntry&) const = default;
};

RecentProjectEntry describe_recent_project(std::string_view root);

// One OPEN PROJECT: discovery plus parsing of the folder (or `.krproj` path) and
// the recent history update that follows a successful open.
struct OpenProjectResult {
    bool ok = false;
    ProjectLocation location;
    Project project;
    Diagnostics diagnostics;
};

// The user-settings-backed recent-project store and the host actions around it.
// It owns no filesystem writes of its own: store() writes the history into the
// caller's user document, and the caller saves that document with the settings
// layer it already owns.
class ProjectHost {
public:
    // Replaces the history from a loaded user document, validating/deduping it.
    // A malformed stored list never fails a load; the in-memory history is simply
    // the valid subset. The file keeps its bytes until the next settings save.
    void load(const SettingsDocument& user_document);
    // Writes the normalised history into a user settings document. Only the
    // document's recent-project field is changed; the schema values are left
    // alone, and a caller must never pass the project document here.
    void store(SettingsDocument& user_document) const;

    const std::vector<std::string>& recent_roots() const { return roots_; }
    std::vector<RecentProjectEntry> recent_projects() const;

    // OPEN PROJECT: discovers the root's project file, loads and validates it,
    // and records the root only when the load succeeded. The caller has already
    // run the folder picker; an empty path is an error, and cancellation is the
    // caller's separate refusal case.
    OpenProjectResult open(std::string_view folder_or_file);

    // Records an existing folder as the most recent root (after OPEN PROJECT, or
    // after the New Project wizard wrote the document). Returns false and leaves
    // the history unchanged when the path is not an existing directory.
    bool record(std::string_view root);
    bool forget(std::string_view root);
    bool contains(std::string_view root) const;

private:
    std::vector<std::string> roots_;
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
