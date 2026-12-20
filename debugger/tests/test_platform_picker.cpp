#include "test_framework.h"

#include <string>
#include <vector>

#include "krdbg/file_filters.h"
#include "krdbg/picker.h"
#include "krdbg/window.h"
#include "../src/platform/multi_file_picker.h"

namespace platform = krdbg::platform;

namespace {

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string join_patterns(const std::vector<std::string>& patterns,
                          char separator) {
    std::string joined;
    for (const std::string& pattern : patterns) {
        if (!joined.empty()) {
            joined.push_back(separator);
        }
        joined += pattern;
    }
    return joined;
}

} // namespace

// The multi-select ADD FILES picker opens on the source extensions, then an
// all-files row. The single-select LOAD picker's target-aware image/project
// filters stay exactly as they were.
KRDBG_TEST(platform_multi_picker_filters_lead_with_sources_and_keep_open_filters) {
    const std::vector<platform::FileFilter> filters =
        platform::source_selection_filters();
    CHECK_EQ(filters.size(), static_cast<std::size_t>(2));
    if (filters.size() == 2U) {
        CHECK_EQ(filters[0].label,
                 std::string("Source and assembly files"));
        CHECK_EQ(join_patterns(filters[0].patterns, ' '),
                 std::string("*.c *.cc *.cpp *.cxx *.s"));
        CHECK_EQ(filters[1].label, std::string("All files"));
        CHECK_EQ(join_patterns(filters[1].patterns, ' '), std::string("*"));
    }

    const std::vector<platform::FileFilter> load =
        platform::load_file_filters("kr216");
    CHECK_EQ(load.size(), static_cast<std::size_t>(6));
    if (load.size() == 6U) {
        CHECK_EQ(load[0].label,
                 std::string("kr216 projects, images and sources"));
        CHECK_EQ(load[3].label, std::string("Project files"));
    }
}

// Every multi-select filter row renders on Win32 as its label plus one
// semicolon-joined pattern string; the all-files star uses the Windows "*.*"
// spelling, exactly like the existing OPENFILENAME filter string.
KRDBG_TEST(platform_multi_picker_windows_filter_patterns_differ_from_posix) {
    const std::vector<platform::FileFilter> filters =
        platform::source_selection_filters();
    CHECK_EQ(filters.size(), static_cast<std::size_t>(2));
    if (filters.size() == 2U) {
        CHECK_EQ(platform::windows_filter_patterns(filters[0]),
                 std::string("*.c;*.cc;*.cpp;*.cxx;*.s"));
        CHECK_EQ(platform::windows_filter_patterns(filters[1]),
                 std::string("*.*"));
    }
}

// zenity gets --multiple plus the escaped newline separator it unescapes, and
// kdialog gets --multiple --separate-output; both print one path per line. The
// start directory is forwarded and the filter rows match the shared model.
KRDBG_TEST(platform_multi_picker_commands_select_multiple_one_path_per_line) {
    const std::vector<std::string> commands =
        platform::multi_file_picker_commands("/home/me/My Projects", "kr216");
    CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
    if (commands.size() != 2U) {
        return;
    }
    const std::string& zenity = commands[0];
    const std::string& kdialog = commands[1];
    CHECK(contains(zenity, "zenity --file-selection --multiple"));
    // Two characters, backslash then n: zenity runs the separator through
    // g_strcompress, producing a real newline between selected paths.
    CHECK(contains(zenity, "--separator='\\n'"));
    CHECK(contains(zenity, "--filename='/home/me/My Projects/'"));
    CHECK(contains(zenity,
                   "--file-filter='Source and assembly files | "
                   "*.c *.cc *.cpp *.cxx *.s'"));
    CHECK(contains(zenity, "--file-filter='All files | *'"));
    CHECK(contains(zenity, "2>/dev/null"));
    CHECK(!contains(zenity, "images and sources"));
    CHECK(!contains(zenity, "Project files"));
    CHECK(zenity.find("--file-filter='Source and assembly files") <
          zenity.find("--file-filter='All files"));

    CHECK(contains(kdialog,
                   "kdialog --multiple --separate-output --getopenfilename"));
    CHECK(contains(kdialog, "'/home/me/My Projects'"));
    CHECK(contains(kdialog,
                   "'Source and assembly files (*.c *.cc *.cpp *.cxx *.s)|"
                   "All files (*)'"));
    CHECK(contains(kdialog, "2>/dev/null"));
    CHECK(!contains(kdialog, "images and sources"));
    CHECK(!contains(kdialog, "Project files"));
}

// The source filter list serves all three known target ids; an unknown target
// still gets the shared source rows. With no start directory neither tool is
// given a seed, and a hostile target id never reaches the command string.
KRDBG_TEST(platform_multi_picker_commands_cover_targets_without_quoting_the_target) {
    for (const char* target : {"kr32", "kr216", "kr232", "unknown", ""}) {
        const std::vector<std::string> commands =
            platform::multi_file_picker_commands("/work", target);
        CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
        if (commands.size() != 2U) {
            continue;
        }
        CHECK(contains(commands[0],
                       "--file-filter='Source and assembly files | "
                       "*.c *.cc *.cpp *.cxx *.s'"));
        CHECK(contains(commands[1],
                       "'Source and assembly files "
                       "(*.c *.cc *.cpp *.cxx *.s)|All files (*)'"));
    }

    const std::vector<std::string> bare =
        platform::multi_file_picker_commands({}, {});
    CHECK_EQ(bare.size(), static_cast<std::size_t>(2));
    if (bare.size() == 2U) {
        CHECK(!contains(bare[0], "--filename"));
        CHECK(contains(bare[1], "--getopenfilename . "));
    }

    const std::vector<std::string> hostile_target =
        platform::multi_file_picker_commands(
            "", "kr216'; touch /tmp/pwned; echo '");
    CHECK_EQ(hostile_target.size(), static_cast<std::size_t>(2));
    if (hostile_target.size() == 2U) {
        CHECK(!contains(hostile_target[0], "pwned"));
        CHECK(!contains(hostile_target[1], "pwned"));
    }
}

// The user-supplied start directory stays one quoted shell word in both tools:
// a quote cannot close it and a metacharacter cannot start another command.
KRDBG_TEST(platform_multi_picker_commands_quote_the_start_directory) {
    const std::string directory = "/home/me/x'; touch /tmp/pwned; echo '";
    const std::vector<std::string> commands =
        platform::multi_file_picker_commands(directory, "kr216");
    CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
    if (commands.size() != 2U) {
        return;
    }
    CHECK(contains(commands[0],
                   "--filename=" + platform::shell_quote(directory + "/")));
    CHECK(contains(commands[1], platform::shell_quote(directory)));
    CHECK(contains(commands[0], "\\''"));
    CHECK(contains(commands[1], "\\''"));
}

// Multi-select output is newline-separated paths in the order the picker
// printed them. Spaces inside a path are kept, CRLF is trimmed, blank lines are
// skipped, and a missing final newline is fine.
KRDBG_TEST(platform_multi_picker_output_parses_newline_paths_in_order) {
    std::vector<std::string> paths = {"sentinel"};
    CHECK(platform::multi_picker_output_paths(
        0, "/src/a.c\n/src/two words.cpp\n/src/three.s\n", paths));
    CHECK_EQ(paths.size(), static_cast<std::size_t>(3));
    if (paths.size() == 3U) {
        CHECK_EQ(paths[0], std::string("/src/a.c"));
        CHECK_EQ(paths[1], std::string("/src/two words.cpp"));
        CHECK_EQ(paths[2], std::string("/src/three.s"));
    }

    paths = {"sentinel"};
    CHECK(platform::multi_picker_output_paths(
        0, "\r\nC:\\work\\one.c\r\n\r\nC:\\work\\two.c", paths));
    CHECK_EQ(paths.size(), static_cast<std::size_t>(2));
    if (paths.size() == 2U) {
        CHECK_EQ(paths[0], std::string("C:\\work\\one.c"));
        CHECK_EQ(paths[1], std::string("C:\\work\\two.c"));
    }

    // Repeated selections are preserved in the order reported, and a trailing
    // separator alone does not add an empty path.
    paths = {"sentinel"};
    CHECK(platform::multi_picker_output_paths(0, "/src/a.c\n/src/a.c\n\n", paths));
    CHECK_EQ(paths.size(), static_cast<std::size_t>(2));
    if (paths.size() == 2U) {
        CHECK_EQ(paths[0], std::string("/src/a.c"));
        CHECK_EQ(paths[1], std::string("/src/a.c"));
    }
}

// The cancellation contract shared with the single-select picker: only a
// successful exit with at least one non-empty path line is a selection. Every
// false case leaves the caller's paths untouched.
KRDBG_TEST(platform_multi_picker_output_refuses_nonzero_and_empty_results) {
    std::vector<std::string> paths = {"sentinel"};
    CHECK(!platform::multi_picker_output_paths(1, "/src/a.c\n/src/b.c\n", paths));
    CHECK(!platform::multi_picker_output_paths(-1, "/src/a.c\n", paths));
    CHECK(!platform::multi_picker_output_paths(0, "", paths));
    CHECK(!platform::multi_picker_output_paths(0, "\n", paths));
    CHECK(!platform::multi_picker_output_paths(0, "\r\n\r\n", paths));
    CHECK(!platform::multi_picker_output_paths(0, "\n\n", paths));
    CHECK_EQ(paths.size(), static_cast<std::size_t>(1));
    if (paths.size() == 1U) {
        CHECK_EQ(paths[0], std::string("sentinel"));
    }
}

// The null presenter has no multi-select picker (the krdbg_tests platform):
// like the existing single-select fake it refuses with no paths and an empty
// error, and has_file_picker() stays false. The existing single-select entry
// point keeps its own null contract.
KRDBG_TEST(platform_multi_picker_null_platform_refuses_like_the_single_fake) {
    std::vector<std::string> paths = {"sentinel"};
    std::string error = "stale error";
    CHECK(!platform::open_files_dialog({}, {}, paths, error));
    CHECK_EQ(paths.size(), static_cast<std::size_t>(1));
    if (paths.size() == 1U) {
        CHECK_EQ(paths[0], std::string("sentinel"));
    }
    CHECK(error.empty());
    CHECK(!platform::has_file_picker());

    std::vector<std::string> empty;
    error = "stale error";
    CHECK(!platform::open_files_dialog("/tmp", "kr216", empty, error));
    CHECK(empty.empty());
    CHECK(error.empty());

    std::string single = "sentinel-single";
    CHECK(!platform::open_file_dialog(single, "/tmp", "kr216"));
    CHECK_EQ(single, std::string("sentinel-single"));
}

// Open Project is a single-select dialog with its own project filter rows: the
// active model's v2 extension first and Legacy `.krproj` separate. It must not
// inherit the multi-select ADD FILES flags or the LOAD picker's source and
// image rows, and the multi-select helpers stay as they were.
KRDBG_TEST(platform_project_picker_is_single_select_and_keeps_legacy_separate) {
    const std::vector<platform::FileFilter> rows =
        platform::project_file_filters("kr216");
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    if (rows.size() == 2U) {
        CHECK_EQ(rows[0].label, std::string("kr216 projects"));
        CHECK_EQ(join_patterns(rows[0].patterns, ' '),
                 std::string("*.kr216proj"));
        CHECK_EQ(rows[1].label, std::string("Legacy projects"));
        CHECK_EQ(join_patterns(rows[1].patterns, ' '),
                 std::string("*.krproj"));
    }
    const std::vector<std::string> commands =
        platform::project_file_picker_commands("/work", "kr216");
    CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
    if (commands.size() == 2U) {
        CHECK(contains(commands[0], "--file-filter='kr216 projects | *.kr216proj'"));
        CHECK(contains(commands[0],
                       "--file-filter='Legacy projects | *.krproj'"));
        CHECK(!contains(commands[0], "--multiple"));
        CHECK(!contains(commands[0], "--separator"));
        CHECK(!contains(commands[0], "Source and assembly files"));
        CHECK(contains(commands[1],
                       "'kr216 projects (*.kr216proj)|Legacy projects (*.krproj)'"));
        CHECK(!contains(commands[1], "--multiple"));
        CHECK(!contains(commands[1], "--separate-output"));
        CHECK(!contains(commands[1], "Source and assembly files"));
    }

    // The multi-select ADD FILES helper still leads with the source rows.
    const std::vector<std::string> multi =
        platform::multi_file_picker_commands("/work", "kr216");
    CHECK_EQ(multi.size(), static_cast<std::size_t>(2));
    if (multi.size() == 2U) {
        CHECK(contains(multi[0], "zenity --file-selection --multiple"));
        CHECK(contains(multi[0],
                       "--file-filter='Source and assembly files | "
                       "*.c *.cc *.cpp *.cxx *.s'"));
        CHECK(!contains(multi[0], "Legacy projects"));
    }

    // Null presenter: no project picker, path untouched, no error to report.
    std::string path = "sentinel";
    CHECK(!platform::open_project_file_dialog(path, "/work", "kr216"));
    CHECK_EQ(path, std::string("sentinel"));
}
