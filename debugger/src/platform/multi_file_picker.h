#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "krdbg/file_filters.h"
#include "krdbg/picker.h"

// The pure helper layer for the multi-select ADD FILES picker, the companion of
// open_file_dialog(). It lives beside the platform implementations so the
// command strings and the newline-separated result interpretation are testable
// without a display or a linked platform target, like krdbg/picker.h's single-
// select layer. The window code only executes these strings and unwraps their
// output, so nothing except a path is ever interpolated unquoted.
namespace krdbg::platform {

// The ADD FILES filter rows: the target's accepted source extensions first and
// default, then All files. The single-select Open surfaces keep the existing
// load_file_filters() list (image, project, source and all-files rows). Source
// extensions are the same shared C/C++/assembly list as the catalog's
// source_extensions; platform code has no catalog handle, so this is the one
// model both Win32 and zenity/kdialog render.
[[nodiscard]] inline std::vector<FileFilter> source_selection_filters() {
    std::vector<std::string> sources;
    for (const char* pattern : kSourcePatterns) {
        sources.emplace_back(pattern);
    }
    std::vector<FileFilter> filters;
    filters.push_back({"Source and assembly files", std::move(sources)});
    filters.push_back({"All files", {"*"}});
    return filters;
}

// The `zenity --file-selection` filter arguments for source_selection_filters(),
// one `--file-filter='Label | pattern pattern'` per row in order.
[[nodiscard]] inline std::string zenity_source_filter_arguments() {
    std::string arguments;
    for (const FileFilter& filter : source_selection_filters()) {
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

// kdialog's single filter argument for source_selection_filters():
// "Label (pattern pattern)|Label2 (...)". Its first row is the default.
[[nodiscard]] inline std::string kdialog_source_filter_argument() {
    std::string argument;
    for (const FileFilter& filter : source_selection_filters()) {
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

// The Win32 COMDLG_FILTERSPEC pattern half for one filter row: the patterns
// joined by ';', with the all-files star spelled "*.*" as the Windows common
// dialog expects (the same spelling as windows_file_filter_string()).
[[nodiscard]] inline std::string windows_filter_patterns(
    const FileFilter& filter) {
    std::string joined;
    for (const std::string& pattern : filter.patterns) {
        if (!joined.empty()) {
            joined.push_back(';');
        }
        joined += pattern == "*" ? "*.*" : pattern;
    }
    return joined;
}

// The two multi-select commands on Linux, in order: zenity, then the kdialog
// fallback. zenity's --separator gets the two characters "\n" (zenity runs the
// separator through g_strcompress, so it prints one selected path per line);
// kdialog's --separate-output does the same. Both tools open on the source
// filter row above. Only fixed literals and one shell-quoted start directory
// reach these strings; the target id is accepted for the target-aware API
// contract (the source list is shared by the three targets today and may gain
// per-target extensions) and is never interpolated into the command.
[[nodiscard]] inline std::vector<std::string> multi_file_picker_commands(
    std::string_view initial_directory, std::string_view target) {
    (void)target;
    std::string zenity =
        "zenity --file-selection --multiple --separator='\\n'";
    std::string kdialog =
        "kdialog --multiple --separate-output --getopenfilename ";
    if (initial_directory.empty()) {
        // kdialog's own default is the current directory; zenity's is its own
        // default without --filename.
        kdialog += ".";
    } else {
        // zenity's --filename takes the file/directory to preselect, so the
        // trailing separator makes the initial directory itself current.
        zenity +=
            " --filename=" + shell_quote(std::string(initial_directory) + "/");
        kdialog += shell_quote(initial_directory);
    }
    zenity += zenity_source_filter_arguments();
    zenity += " 2>/dev/null";
    kdialog += " " + shell_quote(kdialog_source_filter_argument());
    kdialog += " 2>/dev/null";
    return {std::move(zenity), std::move(kdialog)};
}

// Interprets one multi-select invocation's output. True only when the tool
// exited successfully and printed at least one non-empty path line. There is
// one path per line; trailing CR/LF is stripped from each line, blank lines are
// skipped, and the selected order is preserved. A non-zero exit (cancellation
// or a missing program), empty/blank output and a trailing separator alone are
// all false, leaving `paths` untouched in every false case. A path containing
// a newline cannot be represented by these tools' line-separated output.
[[nodiscard]] inline bool multi_picker_output_paths(
    int exit_code, std::string_view output, std::vector<std::string>& paths) {
    if (exit_code != 0) {
        return false;
    }
    std::vector<std::string> parsed;
    std::size_t start = 0;
    while (start <= output.size()) {
        const std::size_t newline = output.find('\n', start);
        std::string_view line =
            newline == std::string_view::npos
                ? output.substr(start)
                : output.substr(start, newline - start);
        while (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            parsed.emplace_back(line);
        }
        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
    }
    if (parsed.empty()) {
        return false;
    }
    paths = std::move(parsed);
    return true;
}

} // namespace krdbg::platform
