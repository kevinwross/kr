#include "test_framework.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "krdbg/picker.h"
#include "krdbg/window.h"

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

// The user-supplied part of a folder-picker command is one quoted shell word, so
// a directory with a space cannot split into flags and a directory with a shell
// metacharacter cannot run another command.
KRDBG_TEST(picker_folder_commands_quote_the_initial_directory) {
    const std::vector<std::string> commands =
        platform::folder_picker_commands("/home/me/My Projects");
    CHECK_EQ(commands.size(), 2U);
    CHECK(contains(commands[0], "zenity --file-selection --directory"));
    CHECK(contains(commands[0],
                   "--filename='/home/me/My Projects/'"));
    CHECK(contains(commands[0], "2>/dev/null"));
    CHECK(contains(commands[1], "kdialog --getexistingdirectory"));
    CHECK(contains(commands[1],
                   "'/home/me/My Projects'"));
    CHECK(contains(commands[1], "2>/dev/null"));
}

KRDBG_TEST(picker_folder_commands_without_an_initial_directory) {
    const std::vector<std::string> commands =
        platform::folder_picker_commands({});
    CHECK_EQ(commands.size(), 2U);
    // Neither tool gets a positional directory; kdialog's own default is the
    // current directory, which is the documented "no seed" behaviour.
    CHECK(!contains(commands[0], "--filename"));
    CHECK(contains(commands[1], "kdialog --getexistingdirectory ."));
}

// LOAD's filter list: the default row is the active VM's image extension plus
// C/C++/assembly sources, and the image-only, source-only, project,
// all-machine-image and all-files rows stay in that order. The same model feeds
// Win32, zenity and kdialog.
KRDBG_TEST(picker_load_filters_lead_with_the_active_vm_and_sources) {
    const char* targets[] = {"kr32", "kr216", "kr232"};
    for (const char* target : targets) {
        const std::vector<platform::FileFilter> filters =
            platform::load_file_filters(target);
        CHECK_EQ(filters.size(), static_cast<std::size_t>(6));
        if (filters.size() != 6U) {
            continue;
        }
        const std::string vm(target);
        CHECK_EQ(filters[0].label, vm + " projects, images and sources");
        CHECK_EQ(join_patterns(filters[0].patterns, ' '),
                 "*." + vm + " *.c *.cc *.cpp *.cxx *.s " +
                     std::string("*.kr32proj *.kr216proj *.kr232proj *.krproj"));
        CHECK_EQ(filters[1].label, vm + " images");
        CHECK_EQ(join_patterns(filters[1].patterns, ' '), "*." + vm);
        CHECK_EQ(filters[2].label, std::string("Source and assembly files"));
        CHECK_EQ(join_patterns(filters[2].patterns, ' '),
                 std::string("*.c *.cc *.cpp *.cxx *.s"));
        CHECK_EQ(filters[3].label, std::string("Project files"));
        CHECK_EQ(join_patterns(filters[3].patterns, ' '),
                 std::string("*.kr32proj *.kr216proj *.kr232proj *.krproj"));
        CHECK_EQ(filters[4].label, std::string("All machine images"));
        CHECK_EQ(join_patterns(filters[4].patterns, ' '),
                 std::string("*.kr32 *.kr216 *.kr232 *.bin"));
        CHECK_EQ(filters[5].label, std::string("All files"));
        CHECK_EQ(join_patterns(filters[5].patterns, ' '), std::string("*"));
    }
}

// With no active target (or one the debugger does not build) the default row
// opens on every machine image plus sources; the image-only row is the same
// machine-image list, so no VM is silently preferred.
KRDBG_TEST(picker_load_filters_without_a_target_default_to_machine_images) {
    const char* targets[] = {"", "kr16", "unknown"};
    for (const char* target : targets) {
        const std::vector<platform::FileFilter> filters =
            platform::load_file_filters(target);
        CHECK_EQ(filters.size(), static_cast<std::size_t>(6));
        if (filters.size() != 6U) {
            continue;
        }
        CHECK_EQ(filters[0].label,
                 std::string("Projects, machine images and sources"));
        CHECK_EQ(join_patterns(filters[0].patterns, ' '),
                 std::string("*.kr32 *.kr216 *.kr232 *.bin *.c *.cc *.cpp *.cxx "
                             "*.s *.kr32proj *.kr216proj *.kr232proj *.krproj"));
        CHECK_EQ(filters[1].label, std::string("Machine images"));
        CHECK_EQ(join_patterns(filters[1].patterns, ' '),
                 std::string("*.kr32 *.kr216 *.kr232 *.bin"));
        CHECK_EQ(filters[2].label, std::string("Source and assembly files"));
        CHECK_EQ(filters[3].label, std::string("Project files"));
        CHECK_EQ(filters[4].label, std::string("All machine images"));
        CHECK_EQ(filters[5].label, std::string("All files"));
    }
}

// The Win32 filter list is a NUL-separated multi-string: label, patterns joined
// by ';', for every row, then the extra terminating NUL. It is built from the
// shared list rather than hand-maintained in the window code.
KRDBG_TEST(picker_windows_filter_string_matches_the_shared_list) {
    const char expected[] =
        "kr216 projects, images and sources\0*.kr216;*.c;*.cc;*.cpp;*.cxx;*.s;*.kr32proj;*.kr216proj;*.kr232proj;*.krproj\0"
        "kr216 images\0*.kr216\0"
        "Source and assembly files\0*.c;*.cc;*.cpp;*.cxx;*.s\0"
        "Project files\0*.kr32proj;*.kr216proj;*.kr232proj;*.krproj\0"
        "All machine images\0*.kr32;*.kr216;*.kr232;*.bin\0"
        "All files\0*.*\0\0";
    const std::string actual = platform::windows_file_filter_string("kr216");
    CHECK_EQ(actual, std::string(expected, sizeof(expected) - 1));
    CHECK_EQ(actual.size(), sizeof(expected) - 1);
    CHECK_EQ(actual.back(), '\0');
    // The all-files row keeps the common dialog's "*.*" spelling on Windows.
    CHECK(contains(actual, std::string("All files") + '\0' + "*.*"));
    // The shared model still carries "*" for the POSIX tools.
    const std::vector<platform::FileFilter> filters =
        platform::load_file_filters("kr216");
    CHECK(!filters.empty() && filters.back().patterns.size() == 1U &&
          filters.back().patterns.front() == "*");
}

// Open Project's filter list is not LOAD's: a known target opens on exactly its
// own v2 project extension, Legacy `.krproj` is a separate row (the migration
// prompt is an explicit choice, never the default), and no source/image rows
// appear. Without a known target the default row accepts every v2 project
// extension and no model is preferred.
KRDBG_TEST(picker_project_filters_lead_with_the_active_model_and_keep_legacy_separate) {
    const char* targets[] = {"kr32", "kr216", "kr232"};
    for (const char* target : targets) {
        const std::vector<platform::FileFilter> filters =
            platform::project_file_filters(target);
        CHECK_EQ(filters.size(), static_cast<std::size_t>(2));
        if (filters.size() != 2U) {
            continue;
        }
        const std::string vm(target);
        CHECK_EQ(filters[0].label, vm + " projects");
        CHECK_EQ(join_patterns(filters[0].patterns, ' '),
                 "*." + vm + "proj");
        CHECK_EQ(filters[1].label, std::string("Legacy projects"));
        CHECK_EQ(join_patterns(filters[1].patterns, ' '),
                 std::string("*.krproj"));
    }
    const char* fallbacks[] = {"", "kr16", "unknown"};
    for (const char* target : fallbacks) {
        const std::vector<platform::FileFilter> filters =
            platform::project_file_filters(target);
        CHECK_EQ(filters.size(), static_cast<std::size_t>(2));
        if (filters.size() != 2U) {
            continue;
        }
        CHECK_EQ(filters[0].label, std::string("Project files"));
        CHECK_EQ(join_patterns(filters[0].patterns, ' '),
                 std::string("*.kr32proj *.kr216proj *.kr232proj"));
        CHECK_EQ(filters[1].label, std::string("Legacy projects"));
        CHECK_EQ(join_patterns(filters[1].patterns, ' '),
                 std::string("*.krproj"));
    }
    // The LOAD picker's model is unchanged by the project rows above.
    const std::vector<platform::FileFilter> load =
        platform::load_file_filters("kr232");
    CHECK_EQ(load.size(), static_cast<std::size_t>(6));
    if (load.size() == 6U) {
        CHECK_EQ(load[0].label,
                 std::string("kr232 projects, images and sources"));
        CHECK_EQ(load[3].label, std::string("Project files"));
    }
}

// Open Project is a single-select file dialog: zenity and kdialog render the
// project rows with no multi-selection flags, and both start in the project
// directory (the initial directory is one quoted shell word).
KRDBG_TEST(picker_project_picker_commands_are_target_aware_and_start_in_the_project) {
    const std::vector<std::string> commands =
        platform::project_file_picker_commands("/home/me/My Projects", "kr232");
    CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
    if (commands.size() != 2U) {
        return;
    }
    const std::string& zenity = commands[0];
    const std::string& kdialog = commands[1];
    CHECK_EQ(zenity, std::string(
        "zenity --file-selection --filename='/home/me/My Projects/' "
        "--file-filter='kr232 projects | *.kr232proj' "
        "--file-filter='Legacy projects | *.krproj' 2>/dev/null"));
    CHECK_EQ(kdialog, std::string(
        "kdialog --getopenfilename '/home/me/My Projects' "
        "'kr232 projects (*.kr232proj)|Legacy projects (*.krproj)' "
        "2>/dev/null"));
    CHECK(zenity.find("kr232 projects") < zenity.find("Legacy projects"));
    CHECK(!contains(zenity, "--multiple"));
    CHECK(!contains(zenity, "*.kr32proj"));
    CHECK(!contains(zenity, "*.c"));
    CHECK(!contains(kdialog, "--multiple"));
    CHECK(!contains(kdialog, "images"));
    CHECK(!contains(kdialog, "All files"));

    // A known target never gets another model's v2 extension in its default
    // row; Legacy stays selectable as its own row.
    for (const char* target : {"kr32", "kr216"}) {
        const std::vector<std::string> vm_commands =
            platform::project_file_picker_commands({}, target);
        CHECK_EQ(vm_commands.size(), static_cast<std::size_t>(2));
        if (vm_commands.size() != 2U) {
            continue;
        }
        const std::string vm(target);
        CHECK(contains(vm_commands[0],
                       "--file-filter='" + vm + " projects | *." + vm +
                           "proj'"));
        CHECK(contains(vm_commands[0],
                       "--file-filter='Legacy projects | *.krproj'"));
        CHECK(!contains(vm_commands[0], "--filename"));
        CHECK(contains(vm_commands[1], "kdialog --getopenfilename . "));
        CHECK(contains(vm_commands[1],
                       "'" + vm + " projects (*." + vm +
                           "proj)|Legacy projects (*.krproj)'"));
    }

    // No/unknown target: the default row accepts every v2 project extension,
    // Legacy is still separate, and a hostile target id never reaches the shell.
    for (const char* target : {"", "kr16", "unknown"}) {
        const std::vector<std::string> fallback =
            platform::project_file_picker_commands("", target);
        CHECK_EQ(fallback.size(), static_cast<std::size_t>(2));
        if (fallback.size() != 2U) {
            continue;
        }
        CHECK(contains(fallback[0],
                       "--file-filter='Project files | "
                       "*.kr32proj *.kr216proj *.kr232proj'"));
        CHECK(contains(fallback[0],
                       "--file-filter='Legacy projects | *.krproj'"));
        CHECK(contains(fallback[1],
                       "'Project files (*.kr32proj *.kr216proj *.kr232proj)|"
                       "Legacy projects (*.krproj)'"));
    }
    const std::vector<std::string> hostile_target =
        platform::project_file_picker_commands(
            "", "kr216'; touch /tmp/pwned; echo '");
    CHECK_EQ(hostile_target.size(), static_cast<std::size_t>(2));
    if (hostile_target.size() == 2U) {
        CHECK(!contains(hostile_target[0], "pwned"));
        CHECK(!contains(hostile_target[1], "pwned"));
    }

    const std::string directory = "/home/me/x'; touch /tmp/pwned; echo '";
    const std::vector<std::string> hostile_directory =
        platform::project_file_picker_commands(directory, "kr232");
    CHECK_EQ(hostile_directory.size(), static_cast<std::size_t>(2));
    if (hostile_directory.size() == 2U) {
        CHECK(contains(hostile_directory[0],
                       "--filename=" + platform::shell_quote(directory + "/")));
        CHECK(contains(hostile_directory[1], platform::shell_quote(directory)));
        CHECK(contains(hostile_directory[0], "\\''"));
        CHECK(contains(hostile_directory[1], "\\''"));
    }
}

// The Win32 project filter is the same NUL-separated multi-string shape as the
// LOAD filter but built from project_file_filters(): active model first,
// Legacy separate, no image/source/all-files rows.
KRDBG_TEST(picker_project_windows_filter_string_matches_the_shared_list) {
    const char known[] =
        "kr232 projects\0*.kr232proj\0"
        "Legacy projects\0*.krproj\0\0";
    const std::string actual =
        platform::windows_project_file_filter_string("kr232");
    CHECK_EQ(actual, std::string(known, sizeof(known) - 1));
    CHECK_EQ(actual.size(), sizeof(known) - 1);
    CHECK_EQ(actual.back(), '\0');
    CHECK(!contains(actual, "*.kr32proj"));
    CHECK(!contains(actual, "*.c"));
    CHECK(!contains(actual, "All files"));

    const char fallback[] =
        "Project files\0*.kr32proj;*.kr216proj;*.kr232proj\0"
        "Legacy projects\0*.krproj\0\0";
    for (const char* target : {"", "kr16", "unknown"}) {
        const std::string actual_fallback =
            platform::windows_project_file_filter_string(target);
        CHECK_EQ(actual_fallback, std::string(fallback, sizeof(fallback) - 1));
        CHECK_EQ(actual_fallback.size(), sizeof(fallback) - 1);
    }
    // The LOAD filter string keeps its own rows and default.
    CHECK(contains(platform::windows_file_filter_string("kr232"),
                   std::string("kr232 projects, images and sources") + '\0' +
                       "*.kr232;*.c;*.cc;*.cpp;*.cxx;*.s;*.kr32proj;"
                       "*.kr216proj;*.kr232proj;*.krproj"));
}

// The Linux picker runs zenity and then kdialog, and both open on the same
// target-aware images-and-sources row; every row is present in both tools.
KRDBG_TEST(picker_file_picker_commands_are_target_aware_for_zenity_and_kdialog) {
    const std::vector<std::string> commands =
        platform::file_picker_commands("kr216");
    CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
    if (commands.size() != 2U) {
        return;
    }
    const std::string& zenity = commands[0];
    const std::string& kdialog = commands[1];
    CHECK(contains(zenity, "zenity --file-selection"));
    CHECK(contains(zenity,
                   "--file-filter='kr216 projects, images and sources | "
                   "*.kr216 *.c *.cc *.cpp *.cxx *.s "
                   "*.kr32proj *.kr216proj *.kr232proj *.krproj'"));
    CHECK(contains(zenity, "--file-filter='kr216 images | *.kr216'"));
    CHECK(contains(zenity,
                   "--file-filter='Source and assembly files | "
                   "*.c *.cc *.cpp *.cxx *.s'"));
    CHECK(contains(zenity,
                   "--file-filter='Project files | "
                   "*.kr32proj *.kr216proj *.kr232proj *.krproj'"));
    CHECK(contains(zenity,
                   "--file-filter='All machine images | "
                   "*.kr32 *.kr216 *.kr232 *.bin'"));
    CHECK(contains(zenity, "--file-filter='All files | *'"));
    CHECK(contains(zenity, "2>/dev/null"));
    CHECK(zenity.find("--file-filter='kr216 projects, images and sources") <
          zenity.find("--file-filter='kr216 images |"));
    CHECK(zenity.find("--file-filter='kr216 projects, images and sources") <
          zenity.find("--file-filter='Project files"));

    CHECK(contains(kdialog, "kdialog --getopenfilename . "));
    CHECK(contains(kdialog,
                   "'kr216 projects, images and sources "
                   "(*.kr216 *.c *.cc *.cpp *.cxx *.s "
                   "*.kr32proj *.kr216proj *.kr232proj *.krproj)|"
                   "kr216 images (*.kr216)|"
                   "Source and assembly files (*.c *.cc *.cpp *.cxx *.s)|"
                   "Project files (*.kr32proj *.kr216proj *.kr232proj *.krproj)|"
                   "All machine images (*.kr32 *.kr216 *.kr232 *.bin)|"
                   "All files (*)'"));
    CHECK(contains(kdialog, "2>/dev/null"));
    CHECK(kdialog.find("kr216 projects, images and sources") <
          kdialog.find("Project files"));
}

// The commands follow the session's active target, and an unknown target falls
// back to "Projects, machine images and sources" without leaking user text into the
// shell. The kdialog filter argument stays a single quoted word.
KRDBG_TEST(picker_file_picker_commands_follow_the_target_and_fall_back) {
    for (const char* target : {"kr32", "kr232"}) {
        const std::vector<std::string> commands =
            platform::file_picker_commands(target);
        CHECK_EQ(commands.size(), static_cast<std::size_t>(2));
        if (commands.size() != 2U) {
            continue;
        }
        const std::string vm(target);
        CHECK(contains(commands[0], "--file-filter='" + vm +
                                        " projects, images and sources | *." + vm +
                                        " *.c *.cc *.cpp *.cxx *.s "
                                        "*.kr32proj *.kr216proj *.kr232proj *.krproj'"));
        CHECK(contains(commands[1],
                       "'" + vm + " projects, images and sources (*." + vm +
                           " *.c *.cc *.cpp *.cxx *.s "
                           "*.kr32proj *.kr216proj *.kr232proj *.krproj)|" + vm +
                           " images (*." +
                           vm + ")|"));
    }
    const std::vector<std::string> fallback =
        platform::file_picker_commands("not-a-vm");
    CHECK_EQ(fallback.size(), static_cast<std::size_t>(2));
    if (fallback.size() == 2U) {
        CHECK(contains(fallback[0],
                       "--file-filter='Projects, machine images and sources | "
                       "*.kr32 *.kr216 *.kr232 *.bin *.c *.cc *.cpp *.cxx *.s "
                       "*.kr32proj *.kr216proj *.kr232proj *.krproj'"));
        CHECK(contains(fallback[1],
                       "'Projects, machine images and sources (*.kr32 *.kr216 *.kr232 "
                       "*.bin *.c *.cc *.cpp *.cxx *.s "
                       "*.kr32proj *.kr216proj *.kr232proj *.krproj)|Machine images (*.kr32 "
                       "*.kr216 *.kr232 *.bin)|"));
        CHECK(!contains(fallback[0], "not-a-vm"));
        CHECK(!contains(fallback[1], "not-a-vm"));
    }
}

KRDBG_TEST(picker_shell_quote_makes_one_safe_word) {
    CHECK_EQ(platform::shell_quote("plain"), std::string("'plain'"));
    CHECK_EQ(platform::shell_quote("a b"), std::string("'a b'"));
    CHECK_EQ(platform::shell_quote(""), std::string("''"));
    // The one character that cannot live inside single quotes is closed,
    // escaped and reopened: "it's" -> 'it'\''s'
    CHECK_EQ(platform::shell_quote("it's"), std::string("'it'\\''s'"));
    // Metacharacters and variable syntax stay literal inside the quotes.
    CHECK_EQ(platform::shell_quote("$HOME; rm -rf /"),
             std::string("'$HOME; rm -rf /'"));
}

KRDBG_TEST(picker_injection_in_a_directory_cannot_leave_the_quotes) {
    const std::string hostile = "x'; touch /tmp/pwned; echo '";
    const std::string quoted = platform::shell_quote(hostile);
    // The whole hostile string is one quoted word: every embedded quote was
    // escaped, so the `; touch ...` text sits inside the quoted argument rather
    // than at the top level of the command.
    CHECK_EQ(quoted.front(), '\'');
    CHECK_EQ(quoted.back(), '\'');
    CHECK(contains(quoted, "\\''"));
    CHECK(contains(quoted, "'\\''; touch /tmp/pwned"));
}

// The cancellation contract both pickers share: only a successful exit with a
// non-empty first line is a path.
KRDBG_TEST(picker_result_requires_a_successful_nonempty_line) {
    std::string path = "untouched";
    CHECK(platform::picker_output_path(0, "/tmp/project\n", path));
    CHECK_EQ(path, std::string("/tmp/project"));

    path = "untouched";
    CHECK(!platform::picker_output_path(1, "/tmp/project\n", path));
    CHECK_EQ(path, std::string("untouched"));

    CHECK(!platform::picker_output_path(0, "", path));
    CHECK(!platform::picker_output_path(0, "\n", path));
    CHECK(!platform::picker_output_path(0, "\r\n", path));
    CHECK_EQ(path, std::string("untouched"));

    CHECK(platform::picker_output_path(0, "/tmp/with space\r\n", path));
    CHECK_EQ(path, std::string("/tmp/with space"));
}

// The null presenter has no folder picker: the request is a refusal, and the
// caller's path is never overwritten (the same shape as a cancelled dialog).
KRDBG_TEST(picker_null_platform_refuses_folder_selection) {
    std::string path = "sentinel";
    CHECK(!platform::open_folder_dialog(path));
    CHECK_EQ(path, std::string("sentinel"));
    CHECK(!platform::open_folder_dialog(path, "/tmp"));
    CHECK_EQ(path, std::string("sentinel"));
    CHECK(!platform::has_file_picker());
    CHECK(!platform::has_folder_picker());
}

// The null presenter has no project picker either: the request is a refusal
// with the caller's path untouched, the same shape as a cancelled dialog.
KRDBG_TEST(picker_null_platform_refuses_project_selection) {
    std::string path = "sentinel";
    CHECK(!platform::open_project_file_dialog(path));
    CHECK_EQ(path, std::string("sentinel"));
    CHECK(!platform::open_project_file_dialog(path, "/tmp", "kr232"));
    CHECK_EQ(path, std::string("sentinel"));
    std::string empty;
    CHECK(!platform::open_project_file_dialog(empty, "", ""));
    CHECK(empty.empty());
    CHECK(!platform::has_file_picker());
    CHECK(!platform::has_folder_picker());
}

// The built-in browser is the fallback when neither zenity nor kdialog exists.
// Its state layer is display-independent: directories sort first, entering one
// changes the view, and folder mode refuses a file as a directory choice.
KRDBG_TEST(picker_state_navigates_directories_and_files) {
    namespace fs = std::filesystem;
    const fs::path root =
        fs::path(KRDBG_TEST_TEMP_DIR) / "picker-state-test";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root / "zeta", ignored);
    fs::create_directories(root / "alpha", ignored);
    std::ofstream(root / "beta.txt") << "b";
    std::ofstream(root / "Alpha.txt") << "a";

    platform::PickerState state;
    CHECK(state.open(root, false));
    CHECK_EQ(state.entries().size(), static_cast<std::size_t>(4));
    CHECK(state.entries()[0].name == "alpha");
    CHECK(state.entries()[1].name == "zeta");
    CHECK(state.entries()[0].directory);
    CHECK(state.entries()[2].name == "Alpha.txt");
    CHECK(!state.entries()[2].directory);

    state.select(0);
    std::string chosen;
    CHECK(state.activate(chosen) == platform::PickAction::Changed);
    CHECK_EQ(state.directory(), fs::absolute(root / "alpha"));
    CHECK(state.parent());
    CHECK_EQ(state.directory(), fs::absolute(root));

    state.select(2);
    CHECK(state.activate(chosen) == platform::PickAction::Chosen);
    CHECK_EQ(chosen, std::filesystem::absolute(root / "Alpha.txt").string());

    platform::PickerState folders_only;
    CHECK(folders_only.open(root, true));
    CHECK_EQ(folders_only.entries().size(), static_cast<std::size_t>(2));
    CHECK(folders_only.choose_directory(chosen));
    CHECK_EQ(chosen, fs::absolute(root).string());
    fs::remove_all(root, ignored);
}

// The built-in browser's project fallback shows only project files (the active
// model's v2 extension plus Legacy when given that pattern list): directories
// stay visible, the filter survives entering a folder and navigating back, and
// an empty pattern list keeps the existing show-everything behaviour.
KRDBG_TEST(picker_state_project_filter_limits_file_rows_and_keeps_them_after_navigation) {
    namespace fs = std::filesystem;
    const fs::path root =
        fs::path(KRDBG_TEST_TEMP_DIR) / "picker-project-filter-test";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root / "alpha", ignored);
    fs::create_directories(root / "zeta", ignored);
    std::ofstream(root / "form.kr232proj") << "{}";
    std::ofstream(root / "old.krproj") << "{}";
    std::ofstream(root / "other.kr32proj") << "{}";
    std::ofstream(root / "main.c") << "int main(void) { return 0; }";
    std::ofstream(root / "alpha" / "nested.kr232proj") << "{}";
    std::ofstream(root / "alpha" / "skip.txt") << "x";

    platform::PickerState state;
    CHECK(state.open(root, false, {"*.kr232proj", "*.krproj"}));
    CHECK_EQ(state.entries().size(), static_cast<std::size_t>(4));
    if (state.entries().size() == 4U) {
        CHECK_EQ(state.entries()[0].name, std::string("alpha"));
        CHECK(state.entries()[0].directory);
        CHECK_EQ(state.entries()[1].name, std::string("zeta"));
        CHECK(state.entries()[1].directory);
        CHECK_EQ(state.entries()[2].name, std::string("form.kr232proj"));
        CHECK_EQ(state.entries()[3].name, std::string("old.krproj"));
    }
    state.select(0);
    std::string chosen;
    CHECK(state.activate(chosen) == platform::PickAction::Changed);
    CHECK_EQ(state.directory(), fs::absolute(root / "alpha"));
    CHECK_EQ(state.entries().size(), static_cast<std::size_t>(1));
    if (!state.entries().empty()) {
        CHECK_EQ(state.entries()[0].name, std::string("nested.kr232proj"));
    }
    CHECK(state.parent());
    CHECK_EQ(state.directory(), fs::absolute(root));
    CHECK_EQ(state.entries().size(), static_cast<std::size_t>(4));

    // No pattern list: every file shows, as the existing pickers expect.
    platform::PickerState unfiltered;
    CHECK(unfiltered.open(root, false));
    CHECK_EQ(unfiltered.entries().size(), static_cast<std::size_t>(6));
    // Folder mode still lists only directories regardless of the patterns.
    platform::PickerState folders;
    CHECK(folders.open(root, true, {"*.kr232proj"}));
    CHECK_EQ(folders.entries().size(), static_cast<std::size_t>(2));

    // The glob is case-insensitive; patterns never match a directory name.
    CHECK(platform::picker_name_matches("FORM.KR232PROJ", "*.kr232proj"));
    CHECK(platform::picker_name_matches("a.c", "?.c"));
    CHECK(!platform::picker_name_matches("form.kr32proj", "*.kr232proj"));
    CHECK(!platform::picker_name_matches("form.kr232proj.bak", "*.kr232proj"));
    fs::remove_all(root, ignored);
}
