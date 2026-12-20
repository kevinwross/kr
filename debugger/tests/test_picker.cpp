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
