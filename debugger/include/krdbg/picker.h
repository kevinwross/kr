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

// The `zenity --file-selection` filter arguments for the LOAD picker, one
// `--file-filter='Label | pattern pattern'` per row in load_file_filters()
// order. The first row is therefore zenity's default.
[[nodiscard]] inline std::string zenity_file_filter_arguments(
    std::string_view target) {
    std::string arguments;
    for (const FileFilter& filter : load_file_filters(target)) {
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

// `kdialog --getopenfilename`'s single filter argument:
// "Label (pattern pattern)|Label2 (...)". kdialog uses the first row as its
// default, the target-aware images-and-sources row that Win32 and zenity also
// open on.
[[nodiscard]] inline std::string kdialog_file_filter_argument(
    std::string_view target) {
    std::string argument;
    for (const FileFilter& filter : load_file_filters(target)) {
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

struct PickerEntry {
    std::filesystem::path path;
    std::string name;
    bool directory = false;
};

class PickerState {
public:
    [[nodiscard]] bool open(const std::filesystem::path& seed,
                            bool directories_only);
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
    void read();

    std::filesystem::path directory_;
    std::vector<PickerEntry> entries_;
    std::size_t selected_ = 0;
    bool directories_only_ = false;
};

inline bool PickerState::open(const std::filesystem::path& seed,
                              bool directories_only) {
    directories_only_ = directories_only;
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
    return open(parent_directory, directories_only_);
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
        if (!open(entry.path, directories_only_)) return PickAction::None;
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
