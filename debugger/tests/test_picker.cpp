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
