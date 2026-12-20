#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/settings.h"
#include "recent.h"

namespace krdbg {

// A persisted settings document: one shared section plus one section per stable
// target id ("kr32", "kr16", "kr216", "kr232"). A user document stores the
// values the user chose; a project document stores that checkout's overrides in
// the same shape. The origins inside a section are informational: the layer a
// document is loaded as decides the badge, not the string in the file.
struct SettingsDocument {
    std::uint32_t version = 2;
    SettingsSnapshot shared;
    std::map<std::string, SettingsSnapshot> targets;
    // The startup screen's recent history (docs/project-workflow-implementation.md
    // §6): at most five entries, most recent first, identity canonical path +
    // target. This is a user-document field beside the schema values, not one of
    // them: it is host history the user never edits as a setting, so it does not
    // appear in the settings dialog, and the project document
    // (`.krdbg/settings.json`) never carries it. A missing field is an empty
    // history, so existing version-2 files read unchanged; the host validates,
    // dedups and bounds the list when it uses it (project_host.h).
    std::vector<RecentEntry> recent_entries;
    // The legacy `recent_projects` array of project roots (most recent first).
    // On read it is migrated to project entries when `recent_entries` is absent;
    // on write it is derived from the project entries so older readers keep
    // working. `recent_entries` is the source of truth.
    std::vector<std::string> recent_project_roots;
    // True when the file was the pre-section flat form. The host rewrites it in
    // document form on the next save.
    bool legacy_flat = false;
};

inline constexpr std::uint32_t kSettingsDocumentVersion = 2;

} // namespace krdbg

namespace krdbg::settings_json {

// Canonical JSON for the schema and a snapshot. The schema version is emitted
// as `version`; unknown fields are ignored on read so newer hosts can add them.
// A descriptor's `scope` is emitted as "shared" or "target".
std::string schema_to_json(const SettingsSchema& schema);
bool schema_from_json(std::string_view json, SettingsSchema& schema,
                      std::string& error);

std::string snapshot_to_json(const SettingsSchema& schema,
                             const SettingsSnapshot& snapshot);
bool snapshot_from_json(std::string_view json, const SettingsSchema& schema,
                        SettingsSnapshot& snapshot, std::string& error);

// Parses a descriptor's canonical default_json into its typed value. The
// aggregator calls this to show a real default for a setting nobody set.
bool default_value(const SettingDescriptor& descriptor, SettingValue& value);

// The document form described above. document_from_json accepts a version-1
// flat `{version, values, origins}` file as the shared section (legacy_flat is
// then true); an unknown value id is ignored, an unknown target section is kept
// as loaded.
std::string document_to_json(const SettingsSchema& schema,
                             const SettingsDocument& document);
bool document_from_json(std::string_view json, const SettingsSchema& schema,
                        SettingsDocument& document, std::string& error);

bool load_document_file(const std::string& path, const SettingsSchema& schema,
                        SettingsDocument& document, std::string& error);
bool save_document_file(const std::string& path, const SettingsSchema& schema,
                        const SettingsDocument& document, std::string& error);

// Layer files are host-owned: `.krdbg/settings.json` for the project and the
// user document older hosts already wrote.
bool load_snapshot_file(const std::string& path, const SettingsSchema& schema,
                        SettingsSnapshot& snapshot, std::string& error);
bool save_snapshot_file(const std::string& path, const SettingsSchema& schema,
                        const SettingsSnapshot& snapshot, std::string& error);

// The project settings file for a loaded source or image: the first
// `.krdbg/settings.json` found in an ancestor of the path (its directory when
// the path is a directory). Empty when nothing was found or the path is empty.
std::string discover_project_file(const std::string& loaded_path);

// --- Settings file location -------------------------------------------------
//
// The debugger has exactly one user settings document, and its location is
// resolved deterministically (docs/settings.md §Files). Highest precedence
// first:
//
//   1. `--settings FILE` (explicit; the path is used exactly as given),
//   2. `KRDBG_SETTINGS` (explicit; same rules),
//   3. the platform user config path: `%APPDATA%\krdbg\settings.json` on
//      Windows, `$XDG_CONFIG_HOME/krdbg/settings.json` (or
//      `~/.config/krdbg/settings.json`) elsewhere,
//   4. the local-state fallback: `%LOCALAPPDATA%\krdbg\settings.json` on
//      Windows, `$XDG_STATE_HOME/krdbg/settings.json` (or
//      `~/.local/state/krdbg/settings.json`) elsewhere,
//   5. `<workspace>/.krdbg/user-settings.json`, only when the workspace was
//      configured explicitly (`--source-root` or `--project`). This is
//      deliberately not the project document `.krdbg/settings.json`: a project
//      document is read-only to the debugger and is never written.
//
// An explicit path (1, 2) is never silently redirected: a write failure is
// reported. The user paths fall through in order when the active file cannot be
// created or written, and the file that accepted the write becomes the active
// path for the rest of the session. The resolver itself is pure: the caller
// injects the platform environment so tests are deterministic.
enum class SettingsPathOrigin {
    ExplicitOverride,    // --settings
    ExplicitEnvironment, // KRDBG_SETTINGS
    UserPrimary,         // %APPDATA% / $XDG_CONFIG_HOME / ~/.config
    UserFallback,        // %LOCALAPPDATA% / $XDG_STATE_HOME / ~/.local/state
    Workspace,           // <workspace>/.krdbg/user-settings.json
};

struct SettingsPathCandidate {
    std::string path;
    SettingsPathOrigin origin = SettingsPathOrigin::UserPrimary;
    // True when the user named the path (--settings or KRDBG_SETTINGS): it is
    // used exactly as given and is never replaced by a fallback.
    bool explicit_path = false;
};

// The environment bases. On Windows `app_data` is %APPDATA% and `local_app_data`
// is %LOCALAPPDATA%; elsewhere `app_data` is $XDG_CONFIG_HOME and
// `local_app_data` is $XDG_STATE_HOME. Empty names are absent, so a missing
// environment produces fewer candidates rather than a relative path.
struct SettingsPathInputs {
    std::string override_path;
    std::string environment_path;
    std::string workspace_root;
    std::string app_data;
    std::string local_app_data;
    std::string home;
};

struct SettingsLocation {
    // Active file: the one that was read, or the one the first save creates.
    std::string path;
    SettingsPathOrigin origin = SettingsPathOrigin::UserPrimary;
    bool explicit_path = false;
    // True when an existing document was found at `path`.
    bool exists = false;
    // The user paths to try, in order, when writing `path` fails. Always empty
    // for an explicit path.
    std::vector<std::string> write_fallbacks;
};

// A stable lowercase word for diagnostics and tests: "override", "environment",
// "user", "local", "workspace".
const char* settings_path_origin_name(SettingsPathOrigin origin);

// The candidates in precedence order, with duplicates removed. Explicit inputs
// end the chain: a `--settings` path suppresses the environment path and every
// user fallback.
std::vector<SettingsPathCandidate> settings_path_candidates(
    const SettingsPathInputs& inputs);

// Picks the file to load: the highest-precedence candidate that exists, else
// the highest-precedence candidate (normally the primary user path). The
// returned location also carries the write fallbacks.
SettingsLocation resolve_settings_location(const SettingsPathInputs& inputs);

} // namespace krdbg::settings_json
