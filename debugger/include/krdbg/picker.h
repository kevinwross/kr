#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "krdbg/file_filters.h"

// The POSIX picker *command* layer, split out of the SDL2 window implementation
// so the boundary behaviour is testable without a display: which commands the
// host runs, exactly how one user-supplied directory is quoted, and what a
// picker invocation's output means. The window layer only executes these
// strings, so nothing except a path goes through this header, and the file
// picker's cancellation contract (non-zero exit or an empty line is "the user
// chose nothing") is shared by both pickers.
//
// The commands are fixed program names and flags plus at most one quoted
// directory: no user data is ever interpolated unquoted, and the picker never
// concatenates a shell string from several sources. The implementation is
// header-only so the focused test binary can exercise it without linking a
// display-dependent platform target.
namespace krdbg::platform {

// Single-quotes `text` as one POSIX shell word. An embedded single quote becomes
// the standard close/escape/reopen sequence ("it's" -> "'it'\''s'"), so a
// directory named with a quote, a space, a newline or a shell metacharacter
// cannot change the command. An empty string becomes "''".
[[nodiscard]] inline std::string shell_quote(std::string_view text) {
    std::string quoted("'");
    for (char ch : text) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted.push_back(ch);
        }
    }
    quoted.push_back('\'');
    return quoted;
}

// "zenity --file-selection --directory [--filename=<initial>/] 2>/dev/null"
// followed by
// "kdialog --getexistingdirectory <initial-or-.> 2>/dev/null".
// Both tools print the chosen absolute directory and exit non-zero when the
// dialog is cancelled; the caller tries them in order and stops at the first
// path. An empty `initial_directory` uses each tool's own default directory.
[[nodiscard]] inline std::vector<std::string> folder_picker_commands(
    std::string_view initial_directory) {
    std::string zenity = "zenity --file-selection --directory";
    std::string kdialog = "kdialog --getexistingdirectory ";
    if (initial_directory.empty()) {
        kdialog += ".";
    } else {
        // zenity's --filename takes the file/directory to preselect, so the
        // trailing separator makes the initial directory itself current.
        zenity += " --filename=" + shell_quote(std::string(initial_directory) + "/");
        kdialog += shell_quote(initial_directory);
    }
    zenity += " 2>/dev/null";
    kdialog += " 2>/dev/null";
    return {std::move(zenity), std::move(kdialog)};
}

// The `zenity --file-selection` filter arguments for one shared filter list,
// one `--file-filter='Label | pattern pattern'` per row in order. The first
// row is therefore zenity's default.
[[nodiscard]] inline std::string zenity_filter_arguments(
    const std::vector<FileFilter>& filters) {
    std::string arguments;
    for (const FileFilter& filter : filters) {
        arguments += " --file-filter='";
        arguments += filter.label;
        arguments += " | ";
        bool first = true;
        for (const std::string& pattern : filter.patterns) {
            if (!first) {
                arguments.push_back(' ');
            }
            first = false;
            arguments += pattern;
        }
        arguments += "'";
    }
    return arguments;
}

// `zenity --file-selection` filter arguments for the LOAD picker, one row per
// entry in load_file_filters() order.
[[nodiscard]] inline std::string zenity_file_filter_arguments(
    std::string_view target) {
    return zenity_filter_arguments(load_file_filters(target));
}

// `kdialog --getopenfilename`'s single filter argument for one shared filter
// list: "Label (pattern pattern)|Label2 (...)". kdialog uses the first row as
// its default.
[[nodiscard]] inline std::string kdialog_filter_argument(
    const std::vector<FileFilter>& filters) {
    std::string argument;
    for (const FileFilter& filter : filters) {
        if (!argument.empty()) {
            argument.push_back('|');
        }
        argument += filter.label;
        argument += " (";
        bool first = true;
        for (const std::string& pattern : filter.patterns) {
            if (!first) {
                argument.push_back(' ');
            }
            first = false;
            argument += pattern;
        }
        argument += ")";
    }
    return argument;
}

// `kdialog --getopenfilename`'s single filter argument for the LOAD picker: the
// target-aware images-and-sources row is the default that Win32 and zenity also
// open on.
[[nodiscard]] inline std::string kdialog_file_filter_argument(
    std::string_view target) {
    return kdialog_filter_argument(load_file_filters(target));
}

// The two commands LOAD runs on Linux, in order: zenity, then the kdialog
// fallback. Only fixed literals (and a target id validated into the filter
// list) reach these strings; the kdialog filter argument is one shell-quoted
// word, so a label or pattern could never split into flags.
[[nodiscard]] inline std::vector<std::string> file_picker_commands(
    std::string_view target) {
    std::string zenity = "zenity --file-selection" +
                         zenity_file_filter_arguments(target) + " 2>/dev/null";
    std::string kdialog = "kdialog --getopenfilename . " +
                          shell_quote(kdialog_file_filter_argument(target)) +
                          " 2>/dev/null";
    return {std::move(zenity), std::move(kdialog)};
}

// The `zenity --file-selection` filter arguments for the Open Project picker,
// from project_file_filters() in order: the active model's v2 projects (or all
// v2 projects without a known target) first, then the separate Legacy row.
[[nodiscard]] inline std::string zenity_project_filter_arguments(
    std::string_view target) {
    return zenity_filter_arguments(project_file_filters(target));
}

// kdialog's single filter argument for the Open Project picker; its first row
// is the default the other two hosts also open on.
[[nodiscard]] inline std::string kdialog_project_filter_argument(
    std::string_view target) {
    return kdialog_filter_argument(project_file_filters(target));
}

// The two commands Open Project runs on Linux, in order: zenity, then the
// kdialog fallback. Only fixed literals and the single-quoted start directory
// reach these strings; the target id is validated into the shared filter list
// and is never interpolated. A leading directory makes zenity preselect that
// directory and kdialog start there; an empty directory leaves each tool's own
// default in place (kdialog uses ".").
[[nodiscard]] inline std::vector<std::string> project_file_picker_commands(
    std::string_view initial_directory, std::string_view target) {
    std::string zenity = "zenity --file-selection";
    std::string kdialog = "kdialog --getopenfilename ";
    if (initial_directory.empty()) {
        kdialog += ".";
    } else {
        // zenity's --filename takes the file/directory to preselect, so the
        // trailing separator makes the initial directory itself current.
        zenity +=
            " --filename=" + shell_quote(std::string(initial_directory) + "/");
        kdialog += shell_quote(initial_directory);
    }
    zenity += zenity_project_filter_arguments(target);
    zenity += " 2>/dev/null";
    kdialog += " " + shell_quote(kdialog_project_filter_argument(target));
    kdialog += " 2>/dev/null";
    return {std::move(zenity), std::move(kdialog)};
}

// Interprets one picker invocation. True only when the tool exited successfully
// and printed a non-empty path line; trailing CR/LF is trimmed. A cancelled
// dialog (non-zero exit), a missing program (popen failed, reported as
// non-zero), an empty line and a blank line are all false, and `path` is left
// untouched in every false case.
[[nodiscard]] inline bool picker_output_path(int exit_code,
                                            std::string_view first_line,
                                            std::string& path) {
    if (exit_code != 0) {
        return false;
    }
    while (!first_line.empty() &&
           (first_line.back() == '\r' || first_line.back() == '\n')) {
        first_line.remove_suffix(1);
    }
    if (first_line.empty()) {
        return false;
    }
    path.assign(first_line);
    return true;
}

// A display-independent directory browser used when the host has no native
// picker tool. The SDL2 window renders this state; the tests exercise it without
// a display. Entries are directories first, then files, each group ordered by a
// case-insensitive name. `activate()` enters a directory or chooses a file;
// `choose_directory()` is the folder picker's explicit "use this directory"
// action.
enum class PickAction { None, Changed, Chosen, Cancelled };

// Case-insensitive glob for the built-in browser's file rows: '*' matches any
// run of characters and '?' any one. The patterns come from the shared filter
// lists (for example `*.kr232proj`); directories are always shown and are never
// matched against them.
[[nodiscard]] inline bool picker_name_matches(std::string_view name,
                                              std::string_view pattern) {
    const auto lower = [](char ch) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    };
    std::size_t name_index = 0;
    std::size_t pattern_index = 0;
    std::size_t star = std::string_view::npos;
    std::size_t retry = 0;
    while (name_index < name.size()) {
        if (pattern_index < pattern.size() &&
            (pattern[pattern_index] == '?' ||
             lower(pattern[pattern_index]) == lower(name[name_index]))) {
            ++name_index;
            ++pattern_index;
        } else if (pattern_index < pattern.size() &&
                   pattern[pattern_index] == '*') {
            star = pattern_index++;
            retry = name_index;
        } else if (star != std::string_view::npos) {
            pattern_index = star + 1;
            name_index = ++retry;
        } else {
            return false;
        }
    }
    while (pattern_index < pattern.size() && pattern[pattern_index] == '*') {
        ++pattern_index;
    }
    return pattern_index == pattern.size();
}

struct PickerEntry {
    std::filesystem::path path;
    std::string name;
    bool directory = false;
};

class PickerState {
public:
    // `patterns` optionally limits the file rows (directories stay visible);
    // empty means every file. The filter is kept while navigating directories,
    // so the project picker's built-in fallback does not drop its rows after
    // entering a folder.
    [[nodiscard]] bool open(const std::filesystem::path& seed,
                            bool directories_only,
                            const std::vector<std::string>& patterns = {});
    [[nodiscard]] bool parent();
    [[nodiscard]] bool directories_only() const { return directories_only_; }
    [[nodiscard]] const std::filesystem::path& directory() const {
        return directory_;
    }
    [[nodiscard]] const std::vector<PickerEntry>& entries() const {
        return entries_;
    }
    [[nodiscard]] std::size_t selected() const { return selected_; }
    void select(std::size_t index);
    void move(int delta);
    void page(int rows);
    void begin();
    void end();
    // Enters the selected directory or chooses the selected file.
    [[nodiscard]] PickAction activate(std::string& chosen);
    // Folder mode's explicit choice of the current directory.
    [[nodiscard]] bool choose_directory(std::string& chosen) const;

private:
    bool enter(const std::filesystem::path& seed);
    void read();

    std::filesystem::path directory_;
    std::vector<PickerEntry> entries_;
    std::vector<std::string> patterns_;
    std::size_t selected_ = 0;
    bool directories_only_ = false;
};

inline bool PickerState::open(const std::filesystem::path& seed,
                              bool directories_only,
                              const std::vector<std::string>& patterns) {
    directories_only_ = directories_only;
    patterns_ = patterns;
    return enter(seed);
}

inline bool PickerState::enter(const std::filesystem::path& seed) {
    std::error_code error;
    std::filesystem::path directory = seed;
    if (directory.empty()) {
        directory = std::filesystem::current_path(error);
        if (error) return false;
    }
    if (!std::filesystem::is_directory(directory, error) || error) {
        directory = directory.parent_path();
    }
    if (directory.empty() || !std::filesystem::is_directory(directory, error) ||
        error) {
        directory = std::filesystem::current_path(error);
        if (error) return false;
    }
    directory_ = std::filesystem::absolute(directory, error);
    if (error) directory_ = directory;
    read();
    return true;
}

inline bool PickerState::parent() {
    if (directory_.empty() || directory_ == directory_.root_path()) {
        return false;
    }
    const std::filesystem::path parent_directory = directory_.parent_path();
    if (parent_directory.empty() || parent_directory == directory_) {
        return false;
    }
    return enter(parent_directory);
}

inline void PickerState::select(std::size_t index) {
    selected_ = entries_.empty() ? 0 : std::min(index, entries_.size() - 1);
}

inline void PickerState::move(int delta) {
    if (entries_.empty()) return;
    const auto current = static_cast<long long>(selected_) + delta;
    const auto last = static_cast<long long>(entries_.size()) - 1;
    selected_ = static_cast<std::size_t>(std::clamp(current, 0LL, last));
}

inline void PickerState::page(int rows) {
    move(rows > 0 ? rows : -rows);
}

inline void PickerState::begin() { select(0); }

inline void PickerState::end() {
    if (!entries_.empty()) selected_ = entries_.size() - 1;
}

inline PickAction PickerState::activate(std::string& chosen) {
    if (entries_.empty()) return PickAction::None;
    const PickerEntry& entry = entries_[selected_];
    if (entry.directory) {
        if (!enter(entry.path)) return PickAction::None;
        return PickAction::Changed;
    }
    chosen = entry.path.string();
    return PickAction::Chosen;
}

inline bool PickerState::choose_directory(std::string& chosen) const {
    if (!directories_only_ || directory_.empty()) return false;
    chosen = directory_.string();
    return true;
}

inline void PickerState::read() {
    entries_.clear();
    selected_ = 0;
    std::error_code error;
    std::filesystem::directory_iterator iterator(directory_, error);
    if (error) return;
    for (const std::filesystem::directory_entry& entry : iterator) {
        std::error_code entry_error;
        const bool is_directory = entry.is_directory(entry_error);
        if (entry_error) continue;
        if (directories_only_ && !is_directory) continue;
        if (!is_directory && !patterns_.empty()) {
            const std::string name = entry.path().filename().string();
            bool matches = false;
            for (const std::string& pattern : patterns_) {
                if (picker_name_matches(name, pattern)) {
                    matches = true;
                    break;
                }
            }
            if (!matches) continue;
        }
        entries_.push_back(
            PickerEntry{entry.path(), entry.path().filename().string(),
                        is_directory});
    }
    std::sort(entries_.begin(), entries_.end(),
              [](const PickerEntry& left, const PickerEntry& right) {
                  if (left.directory != right.directory) return left.directory;
                  const auto lower = [](std::string text) {
                      std::transform(text.begin(), text.end(), text.begin(),
                                     [](unsigned char ch) {
                                         return static_cast<char>(std::tolower(ch));
                                     });
                      return text;
                  };
                  return lower(left.name) < lower(right.name);
              });
}

} // namespace krdbg::platform
