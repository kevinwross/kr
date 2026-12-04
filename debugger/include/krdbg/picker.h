#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

} // namespace krdbg::platform
