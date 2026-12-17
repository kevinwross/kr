#include "krdbg/surface.h"

#include "krdbg/disassembly.h"
#include "krdbg/project.h"
#include "krdbg/source_text.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scroll.h"
#include "display_dirty.h"
#include "theme.h"
#include "video_fit.h"

namespace krdbg {
namespace {

constexpr int kMinWidth = 800;
constexpr int kMinHeight = 520;
int row_height() {
    return std::max(16, Canvas::text_height(FontRole::MonoSmall) + 2);
}

int status_bar_height() {
    return std::max(ui::theme::kStatusBarHeight,
                    Canvas::text_height(FontRole::MonoSmall) + 10);
}

int settings_row_height() {
    return std::max(24, Canvas::text_height(FontRole::MonoSmall) + 6);
}

int settings_button_height() {
    return std::max(22, Canvas::text_height(FontRole::MonoSmall) + 8);
}

int settings_group_height() {
    return std::max(22, Canvas::text_height(FontRole::MonoSmall) + 4);
}
constexpr int kPanelCount = 9;
// The chooser shows this many most-recently loaded paths and this many recent
// project roots. The card hides rows that do not fit its height, so these are
// upper bounds, not promises.
constexpr int kMaxRecentFiles = 5;
constexpr int kMaxChooserProjects = 5;

// Startup chooser hit results. The actions are low single digits; each row group
// has its own base so a hit is both a class and an index.
constexpr int kChooserHitNone = -1;
constexpr int kChooserHitOpenProject = 0;
constexpr int kChooserHitNewProject = 1;
constexpr int kChooserHitOpenImage = 2;
constexpr int kChooserHitOpenSource = 3;
constexpr int kChooserHitQuit = 4;
constexpr int kChooserHitProjectBase = 10;
constexpr int kChooserHitRecentBase = 20;

constexpr Color kRunGreen{96, 214, 126, 255};

// 24x24 monochrome mask derived from the KR16 settings gear icon and used by
// the KR32 toolbar (KR32/src/ui/debugger_ui.cpp:49-54).
constexpr std::uint32_t kGearIcon[24] = {
    0x003C00, 0x006600, 0x0E4660, 0x0FC7F0, 0x310098, 0x30000C,
    0x300018, 0x187E10, 0x10C308, 0x71818E, 0xC10083, 0x810081,
    0x810081, 0xF1018F, 0x71830E, 0x10C718, 0x187C10, 0x300008,
    0x30000C, 0x1B0198, 0x0EC770, 0x044620, 0x006600, 0x003C00,
};

std::string hex_value(std::uint64_t value, unsigned bits) {
    const unsigned digits = std::clamp((bits + 3U) / 4U, 1U, 16U);
    char buffer[24] = {};
    std::snprintf(buffer, sizeof(buffer), "%0*llX", static_cast<int>(digits),
                  static_cast<unsigned long long>(value));
    return buffer;
}

// A compact hexadecimal byte count for the MEMORY rows: no padding, so a
// 4 KiB span reads as "1000" whether the target is 16- or 32-bit.
std::string hex_size(std::uint64_t value) {
    char buffer[24] = {};
    std::snprintf(buffer, sizeof(buffer), "%llX",
                  static_cast<unsigned long long>(value));
    return buffer;
}

std::string format_seconds(double seconds) {
    char buffer[32] = {};
    if (seconds < 60.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2fs", seconds);
    } else {
        const int minutes = static_cast<int>(seconds) / 60;
        std::snprintf(buffer, sizeof(buffer), "%d:%04.1fs", minutes,
                      seconds - static_cast<double>(minutes * 60));
    }
    return buffer;
}

std::string format_rate(double rate) {
    char buffer[32] = {};
    if (rate >= 1'000'000'000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2fG/s", rate / 1'000'000'000.0);
    } else if (rate >= 1'000'000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2fM/s", rate / 1'000'000.0);
    } else if (rate >= 1'000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.1fk/s", rate / 1'000.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.0f/s", rate);
    }
    return buffer;
}

std::string clip(std::string_view text, int pixel_width, FontRole role) {
    if (pixel_width <= 0 || Canvas::text_width(text, role) <= pixel_width) {
        return std::string(text);
    }
    std::string result(text);
    while (!result.empty() && Canvas::text_width(result, role) > pixel_width) {
        result.pop_back();
    }
    return result;
}

// Keeps the right side of a path: the file name is the distinctive part when
// a long absolute source path does not fit. The prefix marks the elision.
std::string clip_left(std::string_view text, int pixel_width, FontRole role) {
    if (pixel_width <= 0) {
        return {};
    }
    if (Canvas::text_width(text, role) <= pixel_width) {
        return std::string(text);
    }
    constexpr std::string_view kPrefix = "...";
    const int prefix_width = Canvas::text_width(kPrefix, role);
    if (prefix_width >= pixel_width) {
        return std::string(kPrefix);
    }
    std::size_t keep = text.size();
    std::string result = std::string(kPrefix) + std::string(text.substr(keep));
    while (keep > 0 && Canvas::text_width(result, role) > pixel_width) {
        --keep;
        result = std::string(kPrefix) + std::string(text.substr(keep));
    }
    return result;
}

// Producers can record paths with a mixture of separators (a Windows drive
// prefix and forward-slash include paths, for example). The filesystem accepts
// both on Windows but displays poorly and fails elsewhere, so every displayed
// or opened source path uses the host's preferred separator.
std::string host_path(std::string_view path) {
    std::string result(path);
    const char native = std::filesystem::path::preferred_separator;
    const char other = native == '/' ? '\\' : '/';
    std::replace(result.begin(), result.end(), other, native);
    return result;
}

// The presenters deliver a letter as Event{key = 0, character = code point}
// (WM_CHAR and SDL_TEXTINPUT); function keys keep a namespace key value. A
// shortcut reads the character first and falls back to the key so both shapes
// work, including the test driver that sends raw keys.
int event_character(const platform::Event& event) {
    if (event.character != 0) {
        return event.character;
    }
    if (event.key > 0 && event.key < 0x80) {
        return event.key;
    }
    return 0;
}

bool is_letter(int character, char letter) {
    return character != 0 &&
           std::toupper(static_cast<unsigned char>(character)) ==
               static_cast<unsigned char>(letter);
}

// Canvas pixels are packed 0xAARRGGBB; a text-display cell colour is XRGB8888
// with the high byte ignored. The offscreen terminal canvas is opaque, so the
// alpha byte is dropped when a pixel is copied back into a Color.
Color unpack_color(std::uint32_t packed) {
    return Color{static_cast<std::uint8_t>((packed >> 16) & 0xFFU),
                 static_cast<std::uint8_t>((packed >> 8) & 0xFFU),
                 static_cast<std::uint8_t>(packed & 0xFFU), 255};
}

// The DISPLAY grid's cell metrics. They follow `ui.display_font_scale`, not the
// debugger's `ui.font_scale`: the guest terminal is its own presentation surface,
// so the two scales can be set independently and a debugger-size change never
// reflows the terminal (or the reverse).
int display_cell_width() {
    return std::max(1, Canvas::text_width("M", FontRole::MonoSmall, 1,
                                          FontScope::Display));
}

int display_cell_height() {
    return std::max(1,
                    Canvas::text_height(FontRole::MonoSmall, FontScope::Display));
}

bool display_code_printable(std::uint16_t code) {
    return code >= 32 && code < 127;
}

void draw_button(Canvas& canvas, Rect rect, std::string_view label, Color text_color,
                 Color border_color) {
    if (rect.empty()) {
        return;
    }
    canvas.fill(rect, ui::theme::kPanelAlt);
    canvas.frame(rect, border_color);
    canvas.text(rect.x + 9, rect.y + 3, label, text_color, FontRole::Ui);
}

void draw_small_button(Canvas& canvas, Rect rect, std::string_view label,
                       Color text_color, Color border_color) {
    if (rect.empty()) {
        return;
    }
    canvas.fill(rect, ui::theme::kPanelAlt);
    canvas.frame(rect, border_color);
    canvas.text(rect.x + 4, rect.y + 3, label, text_color, FontRole::MonoSmall);
}

// A chooser action button: a wide target with a centred label and a highlighted
// frame while the pointer is over it.
void draw_chooser_button(Canvas& canvas, Rect rect, std::string_view label,
                         bool hovered, bool active = false) {
    if (rect.empty()) {
        return;
    }
    if (active) {
        // A running action owns a success-green button, independent of hover.
        canvas.fill(rect, ui::theme::kGood);
        canvas.frame(rect, ui::theme::kGood);
        const int text_width = Canvas::text_width(label, FontRole::Ui);
        const int text_y =
            rect.y + (rect.height - Canvas::text_height(FontRole::Ui)) / 2;
        canvas.text(rect.x + (rect.width - text_width) / 2, text_y, label,
                    ui::theme::kBackground, FontRole::Ui);
        return;
    }
    canvas.fill(rect, hovered ? ui::theme::kPanelAlt : ui::theme::kPanel);
    canvas.frame(rect, hovered ? ui::theme::kAccent : ui::theme::kBorder);
    const int text_width = Canvas::text_width(label, FontRole::Ui);
    const int text_y =
        rect.y + (rect.height - Canvas::text_height(FontRole::Ui)) / 2;
    canvas.text(rect.x + (rect.width - text_width) / 2, text_y, label,
                hovered ? ui::theme::kText : ui::theme::kStats, FontRole::Ui);
}

int panel_index(SurfacePanel panel) {
    return static_cast<int>(panel);
}

// The one build-target selector the settings schema publishes. A loaded image
// or source build fixed the machine, so the dialog reports that target instead
// of offering an edit the host would discard as contradicting the program on
// screen.
constexpr std::string_view kTargetSettingId = "cc.target";

// The startup chooser and the New Project wizard name a project root by its last
// two path components: the card has no room for an absolute path, and the tail is
// what distinguishes one project folder from another. The path is drawn in the
// host's preferred separator, like every other displayed path.
std::string display_folder(std::string_view root) {
    if (root.empty()) {
        return "(no folder)";
    }
    const std::filesystem::path path(host_path(root));
    std::vector<std::string> parts;
    for (const std::filesystem::path& part : path) {
        const std::string text = part.generic_string();
        // The iterator yields "/" as a component of a POSIX-rooted path and "C:"
        // for a drive root; neither is a folder name, so skip the separators.
        if (text.empty() || text == "/" || text == "\\") {
            continue;
        }
        parts.push_back(text);
    }
    if (parts.empty()) {
        return host_path(root);
    }
    std::string leaf = parts.back();
    if (parts.size() >= 2) {
        leaf = parts[parts.size() - 2] + "/" + leaf;
    }
    return leaf;
}

// The project's default display name: the folder's leaf name. The project model's
// resolve_name() falls back the same way, so an empty name field writes a
// document whose name still reads as the folder.
std::string project_leaf_name(std::string_view root) {
    if (root.empty()) {
        return "project";
    }
    const std::string leaf =
        std::filesystem::path(host_path(root)).filename().generic_string();
    return leaf.empty() ? std::string("project") : leaf;
}

// The simple-path source extensions (docs/project-manager-plan.md §3): `.c`,
// `.cc`, `.cpp`, `.cxx` and `.s`, case-insensitively.
bool is_project_source_extension(std::string_view extension) {
    std::string lower(extension);
    for (char& ch : lower) {
        ch = static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch)));
    }
    return lower == ".c" || lower == ".cc" || lower == ".cpp" ||
           lower == ".cxx" || lower == ".s";
}

// The SOURCES page scan: every regular file under `root` with a source
// extension, as a portable root-relative path. Hidden entries are skipped, so the
// wizard never proposes `.krdbg/build` objects, `.git` contents or dotfiles. An
// unreadable subdirectory is skipped rather than failing the whole scan; the
// create step validates whatever the user selects.
std::vector<std::string> scan_project_sources(std::string_view root) {
    std::vector<std::string> sources;
    std::error_code code;
    const std::filesystem::path base(host_path(root));
    if (!std::filesystem::is_directory(base, code) || code) {
        return sources;
    }
    std::filesystem::recursive_directory_iterator it(
        base, std::filesystem::directory_options::skip_permission_denied, code);
    const std::filesystem::recursive_directory_iterator end;
    while (!code && it != end) {
        const std::filesystem::directory_entry& entry = *it;
        const std::string name = entry.path().filename().generic_string();
        if (!name.empty() && name.front() == '.') {
            std::error_code directory_code;
            if (entry.is_directory(directory_code)) {
                it.disable_recursion_pending();
            }
            it.increment(code);
            continue;
        }
        std::error_code file_code;
        if (entry.is_regular_file(file_code) &&
            is_project_source_extension(entry.path().extension().generic_string())) {
            const std::filesystem::path relative = entry.path().lexically_relative(base);
            if (!relative.empty()) {
                sources.push_back(relative.generic_string());
            }
        }
        it.increment(code);
    }
    std::sort(sources.begin(), sources.end());
    return sources;
}

// The first error diagnostic as the wizard's one-line banner: "field: message"
// when the failure belongs to a field, the message otherwise. Empty when the
// document is valid.
std::string first_project_error_text(const project::Diagnostics& diagnostics) {
    for (const project::Diagnostic& item : diagnostics.items) {
        if (item.severity == project::DiagnosticSeverity::Error) {
            return project::format_diagnostic(item);
        }
    }
    for (const project::Diagnostic& item : diagnostics.items) {
        return project::format_diagnostic(item);
    }
    return {};
}

// "kr32, kr232" — the PROJECTS row's target column and the review line's
// summary, in canonical target order.
std::string join_targets(const std::vector<std::string>& targets) {
    std::string text;
    for (const std::string& target : targets) {
        if (!text.empty()) {
            text += ", ";
        }
        text += target;
    }
    return text;
}

// The enabled target ids of a project in canonical order: the editor's target
// checkboxes and its selected-target cursor both read this.
std::vector<std::string> enabled_target_ids(const project::Project& model) {
    std::vector<std::string> ids;
    for (const std::string& id : project::target_ids()) {
        if (model.targets.find(id) != model.targets.end()) {
            ids.push_back(id);
        }
    }
    return ids;
}

bool list_contains_normalized(const std::vector<std::string>& list,
                              std::string_view normalized) {
    if (normalized.empty()) {
        return false;
    }
    for (const std::string& raw : list) {
        if (project::normalize_relative_path(raw) == normalized) {
            return true;
        }
    }
    return false;
}

// One row of the TARGETS tab's per-target source-override section. The model
// already validates and persists `TargetProfile::sources`; this struct only
// decides how an existing draft reads. A draft can be invalid because another
// tab made it so (e.g. the SOURCES tab added a unit that is also a target
// addition), so the conflict flags are shown rather than silently hidden.
struct TargetSourceRow {
    enum class Kind { Add, Exclude, Effective };
    Kind kind = Kind::Effective;
    std::string path;          // the document's spelling, so Save round-trips it
    bool from_shared = false;  // Effective: supplied by the shared sources list
    bool conflicts_shared = false;    // Add: an equal shared source exists
    bool conflicts_excluded = false;  // Add: an equal exclusion exists
    bool conflicts_added = false;     // Exclude: an equal addition exists
    bool duplicate = false;           // duplicated inside its own list
    bool stale = false;               // Exclude: no equal shared source
};

// The selected target's source overrides and the resulting effective unit set,
// in draw order: additions, exclusions, then the units the project build would
// compile. Effective resolution mirrors host::ProjectBuilder: shared sources in
// document order minus this target's exclusions, then the target's additions in
// document order, each normalized path appearing once.
std::vector<TargetSourceRow> target_source_rows(
    const project::Project& model, const project::TargetProfile& profile) {
    const auto normalized = [](const std::string& path) {
        return project::normalize_relative_path(path);
    };
    std::vector<TargetSourceRow> rows;
    for (std::size_t index = 0; index < profile.sources.add.size(); ++index) {
        const std::string& raw = profile.sources.add[index];
        const std::string path = normalized(raw);
        if (path.empty()) {
            continue;
        }
        TargetSourceRow row;
        row.kind = TargetSourceRow::Kind::Add;
        row.path = raw;
        row.conflicts_shared = list_contains_normalized(model.sources, path);
        row.conflicts_excluded =
            list_contains_normalized(profile.sources.exclude, path);
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (normalized(profile.sources.add[earlier]) == path) {
                row.duplicate = true;
                break;
            }
        }
        rows.push_back(std::move(row));
    }
    for (std::size_t index = 0; index < profile.sources.exclude.size();
         ++index) {
        const std::string& raw = profile.sources.exclude[index];
        const std::string path = normalized(raw);
        if (path.empty()) {
            continue;
        }
        TargetSourceRow row;
        row.kind = TargetSourceRow::Kind::Exclude;
        row.path = raw;
        row.stale = !list_contains_normalized(model.sources, path);
        row.conflicts_added =
            list_contains_normalized(profile.sources.add, path);
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            if (normalized(profile.sources.exclude[earlier]) == path) {
                row.duplicate = true;
                break;
            }
        }
        rows.push_back(std::move(row));
    }
    std::vector<std::string> units;
    const auto append_effective = [&rows, &units](const std::string& raw,
                                                  const std::string& path,
                                                  bool from_shared) {
        if (units.end() != std::find(units.begin(), units.end(), path)) {
            return;
        }
        units.push_back(path);
        TargetSourceRow row;
        row.kind = TargetSourceRow::Kind::Effective;
        row.path = raw;
        row.from_shared = from_shared;
        rows.push_back(std::move(row));
    };
    for (const std::string& raw : model.sources) {
        const std::string path = normalized(raw);
        if (path.empty() ||
            list_contains_normalized(profile.sources.exclude, path)) {
            continue;
        }
        append_effective(raw, path, true);
    }
    for (const std::string& raw : profile.sources.add) {
        const std::string path = normalized(raw);
        if (path.empty()) {
            continue;
        }
        append_effective(raw, path, false);
    }
    return rows;
}

// A target-source row exactly as the TARGETS tab draws it. The prefix is the
// only marker of its group ("+ add", "- exclude", "= effective"); a note names
// a conflict the shared model would reject or a stale exclusion it ignores.
std::string target_source_row_text(const TargetSourceRow& row) {
    std::string text;
    switch (row.kind) {
    case TargetSourceRow::Kind::Add: text = "+ "; break;
    case TargetSourceRow::Kind::Exclude: text = "- "; break;
    case TargetSourceRow::Kind::Effective: text = "= "; break;
    }
    text += row.path;
    const auto note = [&text](std::string_view value) {
        text += "   ";
        text += value;
    };
    if (row.kind == TargetSourceRow::Kind::Add) {
        if (row.conflicts_shared) {
            note("conflict: also a shared source");
        }
        if (row.conflicts_excluded) {
            note("conflict: also excluded by this target");
        }
        if (row.duplicate) {
            note("duplicate addition");
        }
    } else if (row.kind == TargetSourceRow::Kind::Exclude) {
        if (row.conflicts_added) {
            note("conflict: also added by this target");
        }
        if (row.stale) {
            note("not a shared source; ignored by the build");
        }
        if (row.duplicate) {
            note("duplicate exclusion");
        }
    } else if (!row.from_shared) {
        note("(target addition)");
    }
    return text;
}

// The editor's field diagnostics are the shared model's, plus the one rule the
// model deliberately leaves to the naming side: `name` is not a stored path, but
// it names the default artifact (`<build_root>/<target>/debug/<name>.<target>`),
// so a separator would turn one image name into a directory tree.
project::Diagnostics validate_editor_draft(const project::Project& model,
                                           std::string_view root) {
    project::Diagnostics diagnostics = project::validate_project(model, root);
    if (model.name.find('/') != std::string::npos ||
        model.name.find('\\') != std::string::npos) {
        diagnostics.add_error(
            project::DiagnosticCode::InvalidValue, "name",
            "the project name must not contain a path separator");
    }
    return diagnostics;
}

// The root-relative portable spelling of `absolute` when it stays under `root`;
// empty when the path is outside the project (external sources are Phase 4's
// explicit `external` list, not the editor's Add Files).
std::string relative_to_root(std::string_view root,
                             std::string_view absolute) {
    if (root.empty() || absolute.empty()) {
        return {};
    }
    if (!project::is_absolute_path(absolute)) {
        return {};
    }
    std::error_code code;
    const std::filesystem::path base =
        std::filesystem::absolute(std::filesystem::path(host_path(root)), code)
            .lexically_normal();
    if (code) {
        return {};
    }
    const std::filesystem::path file =
        std::filesystem::path(host_path(absolute)).lexically_normal();
    const std::filesystem::path relative = file.lexically_relative(base);
    if (relative.empty()) {
        return {};
    }
    const std::filesystem::path first = *relative.begin();
    if (first == ".." || first == ".") {
        return {};
    }
    return relative.generic_string();
}

// A comma-separated list field (include paths, defines) as the editor shows and
// edits it. The document stores one array element per entry; the editor's
// single-line control splits and trims so a typed "A=1, B=2" is two entries.
std::string join_list_field(const std::vector<std::string>& values) {
    std::string text;
    for (const std::string& value : values) {
        if (!text.empty()) {
            text += ", ";
        }
        text += value;
    }
    return text;
}

std::vector<std::string> split_list_field(std::string_view text) {
    std::vector<std::string> values;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = text.find(',', start);
        const std::size_t end =
            comma == std::string_view::npos ? text.size() : comma;
        std::size_t begin = start;
        std::size_t finish = end;
        while (begin < finish &&
               (text[begin] == ' ' || text[begin] == '\t')) {
            ++begin;
        }
        while (finish > begin &&
               (text[finish - 1] == ' ' || text[finish - 1] == '\t')) {
            --finish;
        }
        if (finish > begin) {
            values.emplace_back(text.substr(begin, finish - begin));
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return values;
}

// Word-wrap a plain-text log for the read-only build-log view. Newlines are
// preserved as hard breaks; a single over-wide token is split so no content is
// clipped away.
std::vector<std::string> wrap_log_lines(std::string_view text, int pixel_width,
                                        FontRole role) {
    std::vector<std::string> lines;
    std::string current;
    const auto flush = [&]() {
        lines.push_back(current);
        current.clear();
    };
    std::size_t position = 0;
    while (position <= text.size()) {
        const std::size_t newline = text.find('\n', position);
        const std::size_t end =
            newline == std::string_view::npos ? text.size() : newline;
        const std::string_view paragraph = text.substr(position, end - position);
        std::size_t word_start = 0;
        while (word_start <= paragraph.size()) {
            const std::size_t space = paragraph.find(' ', word_start);
            const std::size_t word_end =
                space == std::string_view::npos ? paragraph.size() : space;
            std::string word(paragraph.substr(word_start, word_end - word_start));
            if (!current.empty()) {
                const std::string candidate = current + " " + word;
                if (Canvas::text_width(candidate, role) <= pixel_width) {
                    current = candidate;
                    word.clear();
                } else {
                    flush();
                }
            }
            while (!word.empty()) {
                std::size_t take = word.size();
                while (take > 1 &&
                       Canvas::text_width(word.substr(0, take), role) >
                           pixel_width) {
                    --take;
                }
                current = word.substr(0, take);
                word.erase(0, take);
                if (!word.empty()) {
                    flush();
                }
            }
            if (space == std::string_view::npos) {
                break;
            }
            word_start = space + 1;
        }
        if (newline == std::string_view::npos) {
            break;
        }
        flush();
        position = newline + 1;
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

// Word-wrap compiler diagnostics for the BUILD ERROR popup. Unlike the project
// build log's wrap, a hard line's leading spaces survive so the source excerpt
// and its caret stay column-aligned; continuation lines start at the content
// edge. Every character is either drawn or carried to the next line.
std::vector<std::string> wrap_error_lines(std::string_view text, int pixel_width,
                                          FontRole role) {
    std::vector<std::string> lines;
    std::string current;
    std::size_t position = 0;
    while (position <= text.size()) {
        const std::size_t newline = text.find('\n', position);
        std::string_view paragraph = text.substr(
            position,
            newline == std::string_view::npos ? text.size() - position
                                              : newline - position);
        if (!paragraph.empty() && paragraph.back() == '\r') {
            paragraph.remove_suffix(1);
        }
        std::size_t indent = 0;
        while (indent < paragraph.size() && paragraph[indent] == ' ') {
            ++indent;
        }
        current.assign(paragraph.substr(0, indent));
        std::size_t word_start = indent;
        const auto flush = [&]() {
            lines.push_back(current);
            current.clear();
        };
        while (word_start <= paragraph.size()) {
            const std::size_t space = paragraph.find(' ', word_start);
            const std::size_t word_end =
                space == std::string_view::npos ? paragraph.size() : space;
            std::string word(paragraph.substr(word_start, word_end - word_start));
            if (current.find_first_not_of(' ') != std::string::npos) {
                const std::string candidate = current + " " + word;
                if (Canvas::text_width(candidate, role) <= pixel_width) {
                    current = candidate;
                    word.clear();
                } else {
                    flush();
                }
            }
            while (!word.empty()) {
                std::size_t take = word.size();
                while (take > 1 &&
                       Canvas::text_width(current + word.substr(0, take), role) >
                           pixel_width) {
                    --take;
                }
                current += word.substr(0, take);
                word.erase(0, take);
                if (!word.empty()) {
                    flush();
                }
            }
            if (space == std::string_view::npos) {
                break;
            }
            word_start = space + 1;
        }
        if (newline == std::string_view::npos) {
            break;
        }
        flush();
        position = newline + 1;
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

// A failed source build returns the host's one-line error followed by the
// compiler/linker output on later lines. A plain image-load failure has one
// line and no diagnostics, so it stays a status-bar message; a failure that
// carries tool output or a diagnostic line gets the copyable BUILD ERROR popup.
bool has_build_diagnostics(std::string_view text) {
    if (text.find('\n') != std::string_view::npos) {
        return true;
    }
    return text.find("error:") != std::string_view::npos ||
           text.find("warning:") != std::string_view::npos ||
           text.find("unresolved") != std::string_view::npos ||
           text.find("undefined symbol") != std::string_view::npos ||
           text.find("relocation") != std::string_view::npos;
}

// The status bar keeps one line; the popup keeps the complete text. The first
// non-empty line names the tool that failed ("krc failed", "krld failed").
std::string first_error_line(std::string_view text) {
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find('\n', start);
        std::string_view line = text.substr(
            start, end == std::string_view::npos ? text.size() - start
                                                 : end - start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            return std::string(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return "failed; see ERROR";
}

} // namespace

struct DebuggerSurface::Impl {
    struct ScrollState {
        int offset = 0;
        int content = 0;
        int visible = 0;
        bool dragging = false;
        int drag_origin_y = 0;
        int drag_offset = 0;
        Rect track;
        Rect thumb;
        bool autoscroll = true;
    };

    struct StateRow {
        enum class Kind {
            Blank,
            Context,
            Group,
            Register,
            Flag,
            Matrix,
            Memory,
        };

        Kind kind = Kind::Blank;
        int row_index = 0;
        Rect rect;
        std::string text;
        std::string group;
        int index = 0;
        std::uint32_t context_id = 0;
        unsigned bits = 32;
        ValueFormat format = ValueFormat::Hex;
        bool accent = false;
    };

    struct VarRow {
        int depth = 0;
        int row = 0;
        Rect rect;
        std::string key;
        std::string text;
        std::string value;
        bool expandable = false;
        bool expanded = false;
        bool header = false;
        bool global = false;
        VariableView variable;
        MemberView member;
        bool has_member = false;
    };

    [[nodiscard]] std::vector<VarRow> variable_rows() const;

    enum class ToolbarAction {
        None,
        Run,
        Reset,
        Load,
        Build,
        ShowError,
        Project,
        Kernel,
        StepOver,
        StepIn,
        StepOut,
        ToggleBreakpoint,
        Clr,
        Video,
        Gear,
    };

    Impl(DebugSession& session_ref, IHostServices& host_ref)
        : session(&session_ref), host(&host_ref) {
        apply_presentation_settings();
        recompute_layout();
    }

    void recompute_layout();
    void render(Canvas& canvas);
    void draw_toolbar(Canvas& canvas);
    void draw_status_bar(Canvas& canvas);
    [[nodiscard]] std::string status_line() const;
    void draw_panel(Canvas& canvas, Rect rect, std::string_view title,
                    std::string_view right_label,
                    const std::vector<std::string>& lines, SurfacePanel panel);
    void draw_state_panel(Canvas& canvas);
    void draw_source_panel(Canvas& canvas);
    void draw_disassembly_panel(Canvas& canvas);
    void draw_source_menu(Canvas& canvas);
    void draw_memory_panel(Canvas& canvas);
    void draw_variables_panel(Canvas& canvas);
    void draw_breakpoints_panel(Canvas& canvas);
    void draw_stack_panel(Canvas& canvas);
    void draw_inspector(Canvas& canvas);
    void draw_com_panel(Canvas& canvas);
    void draw_display_panel(Canvas& canvas);
    void draw_display_preview(Canvas& canvas, Rect content);
    void draw_video_preview(Canvas& canvas, Rect content);
    void draw_settings(Canvas& canvas);
    void draw_chooser(Canvas& canvas);
    [[nodiscard]] bool chooser_shown() const;
    [[nodiscard]] int chooser_recent_count() const;
    [[nodiscard]] int chooser_project_count() const;
    [[nodiscard]] int chooser_hit(int x, int y) const;
    void chooser_mouse(const platform::Event& event);
    bool chooser_key(const platform::Event& event);
    void chooser_open();
    void chooser_open_project();
    void chooser_open_project_at(int index);
    void chooser_new_project();
    void chooser_load_recent(int index);
    void remember_recent(const std::string& path);

    // --- PROJECTS rows and the New Project wizard (Phase 2B) -----------------
    // A PROJECTS row: a canonical recent root described from the shared project
    // model. `available` is false when the folder no longer holds a loadable
    // project document; the row keeps its name so the chooser can still say where
    // the project was.
    struct ProjectRow {
        std::string root;
        std::string name;
        std::string targets;
        bool available = false;
    };
    void refresh_chooser_projects();
    [[nodiscard]] std::vector<std::string> chooser_project_rows() const;

    struct ProjectWizardState {
        bool open = false;
        int page = 0;  // 0 = PROJECT, 1 = SOURCES, 2 = TARGETS
        std::string root;
        std::string name;
        std::string description;
        struct SourceRow {
            std::string path;
            bool selected = true;
        };
        std::vector<SourceRow> sources;
        std::array<bool, 3> targets{{true, true, true}};
        // Page 0 focuses the name or the description field; pages 1 and 2 keep a
        // keyboard cursor over the rows so every page is usable without a mouse.
        int field = 0;
        // The name starts as the folder's leaf name. The first typed character
        // replaces it (rather than appending to a name the user did not choose),
        // and an explicit edit stops treating it as a default.
        bool name_pristine = true;
        int source_cursor = 0;
        // First source row visible in the fixed row window; a project can have
        // more source files than the wizard can draw at once.
        int source_scroll = 0;
        int target_cursor = 0;
        std::string error;
    };
    [[nodiscard]] bool wizard_visible() const { return wizard.open; }
    void start_project_wizard(std::string root);
    void wizard_rescan_sources();
    void wizard_next();
    void wizard_back();
    void wizard_cancel();
    void wizard_choose_folder();
    void wizard_create_project();
    void wizard_toggle_source(int index);
    void wizard_toggle_target(int index);
    [[nodiscard]] std::vector<std::string> wizard_source_rows() const;
    [[nodiscard]] std::vector<std::string> wizard_target_rows() const;
    [[nodiscard]] std::vector<std::string> wizard_review_lines() const;
    [[nodiscard]] project::Project wizard_project_model() const;
    [[nodiscard]] int wizard_selected_source_count() const;
    void draw_project_wizard(Canvas& canvas);
    bool wizard_key(const platform::Event& event);
    void wizard_click(const platform::Event& event);
    [[nodiscard]] const char* wizard_primary_label() const;

    // --- Project manager editor (Phase 3) -----------------------------------
    //
    // The editor edits a copy of the open project: `saved` is the committed
    // document, `draft` the user's working copy, and the dirty state is the
    // model inequality. The document is re-parsed only by the host's load; this
    // layer reuses the model's validator and the host's writer, never a parser.
    enum class TargetField {
        Output = 0,
        Optimization,
        Entry,
        Base,
        FarCalls,
        Includes,
        Defines,
    };
    // The LIBRARIES tab rows (Phase 4A). The selected target comes from
    // `target_cursor` (shared with the TARGETS tab); the two manual lists keep
    // the document's order, which is the link order inside its group.
    enum class LibraryRow {
        Target = 0,
        RuntimeMode,
        RuntimeUnits,
        LibrariesMode,
        LibraryObjects,
        LinkOrder,
    };
    struct ProjectEditorState {
        bool open = false;
        int tab = 0;  // 0 General, 1 Sources, 2 Targets, 3 Libraries, 4 Build
        project::Project draft;
        project::Project saved;
        project::ProjectLocation location;
        project::Diagnostics diagnostics;
        // The last action failure or the first field diagnostic; empty while the
        // draft is clean and the last action succeeded.
        std::string error;
        int general_field = 0;  // 0 name, 1 description, 2 build root
        int source_cursor = 0;
        int source_selected = -1;
        int target_cursor = 0;  // index into enabled_target_ids(draft)
        int target_row = 0;     // 0..2 enable, 3+ = TargetField override row
        // The TARGETS tab's per-target source overrides: one selection over the
        // combined additions/exclusions/effective rows, plus the first row drawn
        // when the list needs its own scroll window. Kept separate from the
        // SOURCES tab's `source_selected`, which edits the shared list.
        int target_source_selected = -1;
        int target_source_scroll = 0;
        // Libraries tab keyboard cursor: a LibraryRow index.
        int library_row = 1;
        // One text edit in progress. `edit_field` is the tab-specific field index
        // (general 0..2, targets TargetField, libraries LibraryRow) and
        // `edit_buffer` is what the user is typing; Enter commits, Escape reverts.
        bool editing = false;
        int edit_field = -1;
        std::string edit_buffer;
        // Dirty-close confirmation (SAVE / DISCARD / CANCEL).
        bool confirm = false;
        int confirm_focus = 0;
        // Build tab state. `last_good_images` records the last image a target
        // built successfully, so a later failure can name what still loads.
        std::vector<ProjectBuildStatus> build_results;
        std::map<std::string, std::string> last_good_images;
        std::string build_error;
        std::string build_status;
        // Complete build output plus its read-only, wrapped log overlay.
        std::string build_log;
        int build_log_scroll = 0;
        bool build_log_open = false;
        // The build action currently running. The matching button is drawn in
        // the success colour and the progress sink repaints the editor after
        // every command; both reset when the host returns.
        enum class BuildAction { None, Build, BuildAll, Clean, External };
        BuildAction build_action = BuildAction::None;
        bool build_running = false;
        // The external command (Phase 4A): what the host resolved without running
        // it, its resolution failure, and the confirmation card. `confirmed` in
        // the struct mirrors the host's session trust; the surface never runs the
        // command without it.
        ProjectExternalBuild external;
        std::string external_error;
        bool external_confirm = false;
        int external_focus = 0;  // 0 = TRUST & RUN, 1 = CANCEL
    };
    ProjectEditorState editor;
    // Installed by the windowed host around a build so command progress can
    // redraw immediately instead of waiting for the build to return.
    std::function<void()> repaint_callback;
    // The parts of a closed editor session that outlive it for the same project:
    // the last build's per-target results and complete log, and the target the
    // user last selected. Reopening the editor restores them, so a failed build
    // stays inspectable after DEBUG/CANCEL and the selection does not snap back
    // to the first enabled target. The identity fields key the record: opening a
    // different project starts clean instead of showing another project's log.
    struct ProjectEditorRetained {
        bool valid = false;
        std::string root;
        std::string file;
        std::string target;
        std::vector<ProjectBuildStatus> build_results;
        std::map<std::string, std::string> last_good_images;
        std::string build_error;
        std::string build_status;
        std::string build_log;
        int build_log_scroll = 0;
    };
    ProjectEditorRetained retained_editor;
    [[nodiscard]] bool project_editor_available() const;
    [[nodiscard]] bool project_editor_visible() const { return editor.open; }
    [[nodiscard]] bool project_editor_dirty() const;
    // LOAD/OPEN external-project trust: the waiting request the host reported
    // and the TRUST & RUN / CANCEL card over it. The surface never runs the
    // command itself; TRUST & RUN calls the host, which records the trust and
    // completes the build/load.
    struct ProjectLoadConfirmState {
        bool visible = false;
        ProjectLoadConfirmation request;
        int focus = 0;  // 0 = TRUST & RUN, 1 = CANCEL
    };
    ProjectLoadConfirmState load_confirm;
    // The last successful LOAD/OPEN's target, shown in the status bar so the
    // loaded machine is named after a load that switched target. Cleared by the
    // next action; an error or a running program takes precedence.
    std::string load_notice;
    [[nodiscard]] bool project_load_confirm_begin();
    void project_load_confirm_trust();
    void project_load_confirm_cancel();
    void draw_project_load_confirm(Canvas& canvas);
    bool project_load_confirm_key(const platform::Event& event);
    void project_load_confirm_click(const platform::Event& event);
    // Names the loaded machine when a LOAD/OPEN switched it (the host's active
    // target before and after the load differ); the demo window title derives
    // from the same value.
    void note_load_result(const std::string& before_target);
    void open_project_editor(int tab);
    void close_project_editor();
    // Records the closed editor's build history and target for the same project.
    void retain_project_editor_state();
    // Restores the recorded build history and target selection for this project;
    // the machine on screen (`active_target()`) still wins over the record.
    void restore_project_editor_state();
    void project_editor_request_close();
    // Window-close entry: a dirty draft raises the same SAVE / DISCARD / CANCEL
    // card the editor's own exit paths use. Returns true when the card is now up
    // (the window stays open); false when the editor closed and the window may
    // quit. A later DISCARD/SAVE sets `quit_requested`, so the event's return
    // value closes the window without a second confirmation.
    bool project_editor_request_quit();
    void draw_project_editor(Canvas& canvas);
    void draw_project_editor_confirm(Canvas& canvas);
    void draw_project_editor_log(Canvas& canvas);
    bool project_editor_key(const platform::Event& event);
    void project_editor_click(const platform::Event& event);
    void project_editor_toggle_target(int index);
    void project_editor_add_sources();
    void project_editor_add_folder();
    void project_editor_remove_source();
    void project_editor_move_source(int delta);
    // The TARGETS tab's source-override section acts on the selected target's
    // `TargetProfile::sources` only; the shared `draft.sources` list is never
    // modified here.
    [[nodiscard]] std::vector<TargetSourceRow>
    editor_target_source_entries() const;
    [[nodiscard]] std::vector<std::string> editor_target_source_rows() const;
    [[nodiscard]] int target_source_max_rows() const;
    [[nodiscard]] int target_source_visible_rows() const;
    void clamp_target_source_state();
    void project_editor_target_add_sources();
    void project_editor_target_add_folder();
    void project_editor_target_remove_source();
    void project_editor_target_move_source(int delta);
    void project_editor_target_exclude_source();
    void project_editor_target_include_source();
    void project_editor_toggle_library_mode(int row);
    void project_editor_next_library_target();
    void project_editor_refresh_external();
    void project_editor_request_external_build();
    void project_editor_run_external_build();
    void draw_project_editor_external(Canvas& canvas);
    void project_editor_begin_edit(int field);
    void project_editor_commit_edit();
    void project_editor_cancel_edit();
    // Loads the active target's successful image after a native/external build;
    // returns the target and project-relative image it loaded (both empty when
    // none: clean, a failed build, or no successful requested target). A fallback
    // load also makes the loaded target the active one and selects it in the
    // editor, so the window title, settings target section and Target selection
    // agree with the image on screen.
    struct ProjectAutoLoad {
        std::string target;
        std::string image;
    };
    [[nodiscard]] ProjectAutoLoad project_editor_auto_load(
        const std::string& target);
    // Selects `target` (when enabled) in the editor's TARGETS/LIBRARIES target
    // selection, resetting the per-target source-override selection.
    void project_editor_select_target(const std::string& target);
    [[nodiscard]] std::string editor_field_value(int tab, int field) const;
    void editor_set_field(int tab, int field, const std::string& value);
    [[nodiscard]] std::vector<std::string> editor_rows() const;
    [[nodiscard]] std::vector<std::string> editor_source_rows() const;
    [[nodiscard]] std::vector<std::string> editor_target_rows() const;
    [[nodiscard]] std::vector<std::string> editor_override_rows() const;
    [[nodiscard]] std::vector<std::string> editor_library_rows() const;
    [[nodiscard]] std::vector<std::string> editor_build_rows() const;
    [[nodiscard]] std::string editor_target_id() const;
    [[nodiscard]] const project::TargetProfile* editor_profile() const;
    project::TargetProfile* editor_profile();
    bool project_editor_validate();
    bool project_editor_save();
    bool project_editor_save_as();
    void project_editor_run_build(bool clean, bool all_targets);
    // Repaint through the windowed host's installed callback, if any.
    void repaint_now();
    // Append one build-progress chunk and update the one-line status. A full
    // command line is kept in the log but does not replace the readable unit
    // label (`compiling game.cpp`, `linking image.kr32`) in the status line.
    void project_editor_apply_progress(std::string_view progress);
    // --- BUILD/SETTINGS ERROR popup -----------------------------------------
    // A failed single-source build (or a source LOAD/RESET rebuild that returned
    // compiler/linker diagnostics) retains its complete text here, keeps the
    // status bar to one line, and opens the read-only popup. A failed Settings
    // Apply & Reload rebuild and a rejected settings validation use the same
    // card (`heading` names the failure). A successful action clears the text
    // and hides the toolbar ERROR entry.
    void show_action_error(const std::string& error, bool auto_open,
                           std::string_view heading = "BUILD ERROR");
    void clear_build_error();
    void copy_build_error();
    void close_build_error();
    bool build_error_key(const platform::Event& event);
    void build_error_click(const platform::Event& event);
    void draw_build_error(Canvas& canvas);
    [[nodiscard]] int build_error_line_count() const;
    [[nodiscard]] std::vector<std::string> build_error_lines() const;
    [[nodiscard]] std::vector<const SettingDescriptor*> visible_settings() const;
    // The group list only names groups the current advanced/search filter can
    // put at least one row in; an empty group (a retired setting's group) or a
    // group of advanced-only rows while ADV is off is not offered.
    [[nodiscard]] std::vector<std::size_t> visible_group_indices() const;
    [[nodiscard]] bool setting_matches_filter(
        const SettingDescriptor& setting) const;
    // False for a fixed capability the active machine does not report. The
    // schema's sentinel for that is 0/empty per type (a boolean false is a real
    // report: "no such device"), and such a row is neither a control nor a
    // fact worth a row.
    [[nodiscard]] bool setting_reports_a_value(
        const SettingDescriptor& setting) const;
    void select_first_visible_group();
    [[nodiscard]] std::string setting_text(const SettingDescriptor& setting) const;
    // What the row draws: the stored value plus the provenance a user cannot
    // change — "(read-only)" for a fixed target capability, or the build
    // target's role for the one target selector.
    [[nodiscard]] std::string setting_display_text(
        const SettingDescriptor& setting) const;
    // The build target the dialog names, from the one selector value.
    [[nodiscard]] std::string settings_target() const;
    // "loaded image", "source build" or "next build": what fixed the target.
    [[nodiscard]] std::string settings_target_role() const;
    // True while a loaded program has fixed the machine, so the target row is a
    // report rather than a choice.
    [[nodiscard]] bool target_is_authoritative() const;
    // Read-only capabilities and the authoritative target row do not edit.
    [[nodiscard]] bool setting_locked(const SettingDescriptor& setting) const;
    void draw_settings_legend(Canvas& canvas, int x, int y);
    void apply_presentation_settings();
    void open_settings();
    void close_settings();
    void apply_settings(bool reload);
    void settings_click(const platform::Event& event);
    bool settings_key(const platform::Event& event);
    void draw_scrollbar(Canvas& canvas, SurfacePanel panel);
    void draw_popup(Canvas& canvas);
    void draw_context_menu(Canvas& canvas);
    [[nodiscard]] std::optional<BreakpointView> line_breakpoint(
        const std::string& file, int line) const;
    [[nodiscard]] std::optional<BreakpointView> address_breakpoint(
        std::uint64_t address) const;
    [[nodiscard]] std::optional<BreakpointView> breakpoint_by_id(
        BreakpointId id) const;
    int menu_row_height() const;
    void build_context_menu(int mode, int x, int y);
    void activate_context_menu_item(int index);
    void draw_tooltip(Canvas& canvas);

    [[nodiscard]] Rect panel_rect(SurfacePanel panel) const;
    [[nodiscard]] SurfacePanel panel_at(int x, int y) const;
    [[nodiscard]] ToolbarAction toolbar_at(int x, int y) const;
    void activate(ToolbarAction action);
    void mouse_down(const platform::Event& event);
    void mouse_up();
    void mouse_move(const platform::Event& event);
    void wheel(const platform::Event& event);
    bool key_down(const platform::Event& event);

    [[nodiscard]] ScrollState& scroll_state(SurfacePanel panel);
    [[nodiscard]] const ScrollState& scroll_state(SurfacePanel panel) const;
    [[nodiscard]] int panel_rows(SurfacePanel panel) const;
    // Recomputes the panel's row count from the session and then refreshes its
    // scroll geometry.
    void update_scroll(SurfacePanel panel) const;
    // Refreshes the scroll geometry from a row count the caller already computed.
    // A panel that has just built its rows passes the size here so the frame does
    // not rebuild the same content a second time.
    void update_scroll(SurfacePanel panel, int content) const;
    void clamp_scrolls() const;
    void scroll_click(SurfacePanel panel, int x, int y);
    void scroll_drag(SurfacePanel panel, int y) const;

    [[nodiscard]] std::vector<std::string> source_lines() const;
    [[nodiscard]] std::vector<std::string> memory_lines() const;
    [[nodiscard]] std::vector<std::string> lines_for(SurfacePanel panel) const;
    [[nodiscard]] std::vector<StateRow> state_rows() const;
    // The MEMORY rows the State panel draws, without the group heading. Shared
    // by state_rows() and memory_summary_text() so the headless dump and the
    // panel cannot drift.
    [[nodiscard]] std::vector<std::string> memory_usage_lines() const;
    // The Memory pane's MAP rows: one span per row with its address range and
    // its used/reserved counts. The pane draws these instead of the hexadecimal
    // dump while the MAP view is active, and memory_map_text() returns the same
    // rows so a test can assert them without a screenshot.
    [[nodiscard]] std::vector<std::string> memory_map_lines() const;
    [[nodiscard]] int memory_byte_prefix_width() const;
    [[nodiscard]] int memory_byte_cell_width() const;
    [[nodiscard]] std::string com_title() const;
    [[nodiscard]] std::vector<std::string> com_display_lines() const;
    [[nodiscard]] std::string com_status() const;
    void poll_com();
    void enqueue_com_input(std::uint8_t byte);

    struct SourceState {
        int index = 0;
        bool pinned = false;
        // Picking a file from the source list pins it just long enough to read
        // it; the first execution movement releases that preview pin. The PIN
        // button makes the pin explicit, and an explicit pin survives stepping.
        bool pinned_by_menu = false;
        std::uint64_t pinned_pc = 0;
        bool menu = false;
        Rect menu_rect;
        std::vector<std::string> text;
        std::uint32_t loaded_id = 0xFFFFFFFFU;
    };

    void load_source(int index);
    void sync_source();
    [[nodiscard]] const SourceFile* current_source() const;
    [[nodiscard]] std::string register_text(const RegisterDef& def,
                                            const ScalarValue& value) const;
    void toggle_line_breakpoint(std::string_view file, int line);
    void toggle_address_breakpoint(std::uint64_t address);
    void toggle_current_line_breakpoint();
    [[nodiscard]] bool line_breakpoint_resolved(
        const BreakpointView& breakpoint) const;
    void begin_run();
    void note_stop(const StopResult& result);
    void step_and_note(StepMode mode);
    void forward_video_key(const platform::Event& event);
    // The text display panel (PLAN.md §4.11). The device is independent of the
    // COM port: its tab is first in the strip and it is the default tab when a
    // target provides one.
    [[nodiscard]] bool display_available() const;
    [[nodiscard]] bool display_cell_at(int x, int y, int& row, int& col) const;
    // The DISPLAY grid's cell size in pixels and the client size its next
    // pop-out opens at. Both are computed from the display font scope only, so
    // they are the observable contract for `ui.display_font_scale`.
    [[nodiscard]] Point display_cell_size() const;
    [[nodiscard]] Point display_popout_size() const;
    [[nodiscard]] bool handle_display_key(const platform::Event& event);
    void forward_display_key(const platform::Event& event);
    void refresh_display_canvas(const TextDisplayView& view);
    void present_display_window();

    DebugSession* session = nullptr;
    IHostServices* host = nullptr;
    ProgramInfo program;
    int width = 1440;
    int height = 900;
    SurfaceLayout layout;
    SurfacePanel focus = SurfacePanel::None;
    bool running = false;
    // The last stop the session reported, so the status bar can say why the
    // target is stopped instead of only where (M7.14). A plain step leaves an
    // empty message and shows the PC; a breakpoint/halt/fault names itself.
    StopKind last_stop_kind = StopKind::Retired;
    std::string last_stop_message;
    bool last_stop_known = false;
    std::int64_t run_limit_remaining = 0;
    bool run_limit_active = false;
    bool popup = false;
    bool video_tab = false;
    bool video_popped = false;
    bool video_auto_opened = false;
    bool video_guest_focus = false;
    bool video_fit = true;
    // Presentation preferences, read from the settings layers. They replace
    // the built-in constants that used to be compiled into the surface.
    int com_scrollback_limit = 5000;
    int com_input_cap = 4096;
    int video_popout_width = 640;
    int video_popout_height = 480;
    std::unique_ptr<platform::IVideoWindow> video_window;
    bool display_tab = false;
    bool display_tab_chosen = false;
    bool display_guest_focus = false;
    bool display_popped = false;
    std::unique_ptr<platform::IVideoWindow> display_window;
    // The offscreen canvas the terminal is drawn on once per changed frame, then
    // scaled into the panel and the pop-out window. Rebuilding only when the
    // snapshot changes keeps a 40x24 grid cheap at interactive rates.
    int display_rows = 0;
    int display_cols = 0;
    std::vector<TextCell> display_cells;
    TextCursor display_cursor;
    bool display_snapshot_valid = false;
    // The canvas above is only re-rendered when the diff finds a change; this
    // flag carries that change to the pop-out present, so an idle display does not
    // re-upload a whole frame every UI tick.
    bool display_present_pending = false;
    // A change to `ui.display_font_scale` invalidates the offscreen canvas even
    // when the snapshot is unchanged: the cells are the same, the glyph metrics
    // are not. Painting the pop-out or panel clears it.
    bool display_canvas_scale_dirty = false;
    std::unique_ptr<Canvas> display_canvas;
    std::vector<std::uint8_t> display_frame_bytes;
    bool menu_open = false;
    Rect popup_rect;
    Rect menu_rect;
    int menu_mode = 0;  // 0 = source line, 1 = disassembly address, 2 = bp row
    enum class MenuAction { ToggleExists, ToggleEnabled, Remove, RunTo };
    std::vector<std::string> menu_labels;
    std::vector<MenuAction> menu_actions;
    std::string menu_file;
    int menu_line = 0;
    std::uint64_t menu_address = 0;
    BreakpointId menu_breakpoint = kInvalidBreakpoint;
    bool editing = false;
    std::string edit_buffer;
    std::uint64_t memory_base = 0x2000;
    std::uint64_t memory_edit_byte = static_cast<std::uint64_t>(-1);
    std::string memory_byte_buffer;
    // True while the Memory pane body shows the MAP view instead of the hex
    // dump. The State panel keeps its compact MEMORY group either way; the MAP
    // view is the detail view with addresses, available at every window size.
    bool memory_map_view = false;
    SourceState source_state;
    std::uint64_t disasm_base = 0x1000;
    std::vector<std::uint64_t> disasm_rows;
    struct DisasmEntry {
        std::uint64_t address = 0;
        InstructionView instruction;
        bool valid = false;
    };
    std::vector<DisasmEntry> disasm_entries;
    // The decoded window is a pure function of the loaded program, the PC, the
    // decode geometry and the code bytes at the window. The cached digest folds
    // those bytes in, so a self-modified instruction or a remapped page still
    // re-decodes while an idle frame (the common case) does no decode work.
    struct DisasmCacheKey {
        bool valid = false;
        bool loaded = false;
        std::uint64_t pc = 0;
        std::uint64_t anchor = 0;
        std::uint64_t end = 0;
        std::uint64_t digest = 0;
        unsigned alignment = 1;
        bool variable = false;
    };
    DisasmCacheKey disasm_cache;
    void refresh_disassembly();
    [[nodiscard]] std::uint64_t disassembly_code_digest(std::uint64_t begin,
                                                        std::uint64_t end) const;
    [[nodiscard]] std::uint64_t disasm_address_at(int viewport_row) const;
    int selected_frame = 0;
    struct StateEdit {
        bool active = false;
        std::string group;
        int index = 0;
        unsigned bits = 32;
        ValueFormat format = ValueFormat::Hex;
        std::string buffer;
    };
    StateEdit state_edit;
    std::set<std::string> expanded;
    std::string selected_variable;
    bool inspector_open = false;
    Rect inspector_rect;
    bool inspector_member = false;
    VariableView inspector_variable;
    MemberView inspector_member_view;
    int selected_breakpoint = -1;
    std::vector<std::string> com_lines;
    std::string com_current;
    std::deque<std::uint8_t> com_input;
    bool com_queue_overrun = false;
    std::string tooltip_text;
    Rect tooltip_rect;
    bool tooltip_visible = false;
    bool settings_open = false;
    SettingsSchema settings_schema;
    SettingsSnapshot settings_snapshot;
    SettingsLayer settings_layer = SettingsLayer::User;
    int settings_group = 0;
    int settings_selected = 0;
    bool settings_advanced = false;
    std::string settings_search;
    bool settings_search_focus = false;
    bool settings_editing = false;
    std::string settings_buffer;
    std::string settings_error;
    // The host calls tick() once per frame; headless renders and goldens do not.
    // That documented split is how the surface knows a window exists, so the
    // startup chooser never replaces the committed empty-state golden.
    bool interactive = false;
    bool quit_requested = false;
    // A window-close request while the project editor's dirty-close card is up:
    // the card is answering the window close, so DISCARD/SAVE closes the window
    // instead of returning to the editor. CANCEL clears it.
    bool quit_after_editor_close = false;
    int chooser_hover = -1;
    // The PROJECTS rows are described from the host's recent roots on demand, not
    // every frame: describing a root parses its project document. `projects_dirty`
    // is set by every action that can change the history and by the first tick.
    bool projects_dirty = true;
    int chooser_project_selected = -1;
    std::vector<ProjectRow> chooser_project_rows_cache;
    // The chooser's inline message: the last project action's failure or the
    // notice after a successful creation. It stays in the card, so a refusal does
    // not drop the user out of the chooser.
    std::string chooser_message;
    bool chooser_message_error = false;
    ProjectWizardState wizard;
    std::vector<std::string> recent_files;
    // Per-source text, so switching between files does not re-read the disk and
    // a source dropped from view keeps its scroll-independent text (M7.16).
    std::map<std::uint32_t, std::vector<std::string>> source_cache;
    std::string error_text;
    // The retained tool failure: the complete host error plus compiler/linker
    // output. `build_error_text` survives CLOSE so the toolbar's ERROR button
    // can reopen it; `build_error_notice` reports the last COPY, and `heading`
    // names the card's source ("BUILD ERROR" or "SETTINGS ERROR").
    std::string build_error_text;
    std::string build_error_heading = "BUILD ERROR";
    std::string build_error_notice;
    int build_error_scroll = 0;
    bool build_error_open = false;
    mutable std::array<ScrollState, kPanelCount> scrolls{};
};

void DebuggerSurface::Impl::recompute_layout() {
    width = std::max(kMinWidth, width);
    height = std::max(kMinHeight, height);
    const int w = width;
    const int h = height;

    const int right_width = std::clamp(w * 28 / 100, 270, 420);
    int source_width =
        std::clamp(w * 42 / 100, 160, std::max(160, w - right_width - 300));
    int disassembly_width = w - source_width - right_width;
    if (disassembly_width < 300) {
        disassembly_width = 300;
        source_width = w - disassembly_width - right_width;
    }

    const int content_height = h - status_bar_height();
    const int bottom_height = std::clamp(content_height * 24 / 100, 190, 230);
    const int bottom_top = content_height - bottom_height;
    const int top_height = bottom_top - ui::theme::kToolbarHeight;
    const int source_height = std::max(120, top_height - ui::theme::kMemoryHeight);

    const int variables_width = w * 34 / 100;
    const int breakpoints_width = w * 22 / 100;
    int stack_width = w * 22 / 100;
    int com_width = w - variables_width - breakpoints_width - stack_width;
    const bool display_visible = display_available();
    const bool com_visible = session->com_port() != nullptr ||
                             session->video() != nullptr || display_visible;
    if (!display_visible) {
        display_tab = false;
        display_guest_focus = false;
    }
    if (session->video() == nullptr) {
        video_tab = false;
    } else if (session->com_port() == nullptr && !display_visible) {
        video_tab = true;
    }
    if (display_visible && !display_tab_chosen) {
        // DISPLAY is the default presentation when the target provides one; the
        // COM port is the debug serial stream and keeps its own tab.
        display_tab = true;
        video_tab = false;
    }
    if (!com_visible) {
        stack_width = w - variables_width - breakpoints_width;
        com_width = 0;
    }

    layout.toolbar = Rect{0, 0, w, ui::theme::kToolbarHeight};
    layout.status =
        Rect{0, h - status_bar_height(), w, status_bar_height()};
    layout.source = Rect{0, ui::theme::kToolbarHeight, source_width, source_height};
    layout.disassembly =
        Rect{source_width, ui::theme::kToolbarHeight, disassembly_width, top_height};
    layout.state = Rect{source_width + disassembly_width, ui::theme::kToolbarHeight,
                        right_width, top_height};
    layout.memory = Rect{0, ui::theme::kToolbarHeight + source_height, source_width,
                         ui::theme::kMemoryHeight};
    layout.variables = Rect{0, bottom_top, variables_width, bottom_height};
    layout.breakpoints =
        Rect{variables_width, bottom_top, breakpoints_width, bottom_height};
    layout.call_stack =
        Rect{variables_width + breakpoints_width, bottom_top, stack_width,
             bottom_height};
    layout.com = Rect{variables_width + breakpoints_width + stack_width, bottom_top,
                      com_width, bottom_height};

    int x = 74;
    const auto place = [&x](Rect& rect, std::string_view label) {
        rect = Rect{x, 5, Canvas::text_width(label, FontRole::Ui) + 18, 20};
        x += rect.width + 6;
    };
    place(layout.toolbar_run, "RUN");
    place(layout.toolbar_reset, "RESET");
    place(layout.toolbar_load, "LOAD");
    place(layout.toolbar_build, "BUILD");
    // ERROR appears only while a failed build's text is retained, so a healthy
    // session's toolbar keeps the committed layout.
    if (!build_error_text.empty()) {
        place(layout.toolbar_error, "ERROR");
    } else {
        layout.toolbar_error = Rect{};
    }
    // PROJECT is the manager's entry on a loaded project. Without an open
    // project the button is absent and BUILD keeps its single-source meaning.
    if (project_editor_available()) {
        place(layout.toolbar_project, "PROJECT");
    } else {
        layout.toolbar_project = Rect{};
    }
    layout.kernel_visible = host->supports_kernel_load();
    if (layout.kernel_visible) {
        place(layout.toolbar_kernel, "KERNEL");
    } else {
        layout.toolbar_kernel = Rect{};
    }
    // The instruction-step group needs about 210 px; on a narrow window it is
    // hidden rather than overlapping the stats.
    layout.step_visible = w >= 1100;
    if (layout.step_visible) {
        x += 10;
        place(layout.toolbar_over, "OVER");
        place(layout.toolbar_in, "IN");
        place(layout.toolbar_out, "OUT");
        place(layout.toolbar_breakpoint, "BP");
    } else {
        layout.toolbar_over = {};
        layout.toolbar_in = {};
        layout.toolbar_out = {};
        layout.toolbar_breakpoint = {};
    }
    layout.toolbar_gear = Rect{w - 30, 3, 24, 24};
    const int clr_width = Canvas::text_width("CLR", FontRole::Ui) + 18;
    layout.toolbar_clr = Rect{w - 40 - clr_width, 5, clr_width, 20};
    if (session->video() != nullptr) {
        const int video_width = Canvas::text_width("VIDEO", FontRole::Ui) + 18;
        layout.toolbar_video =
            Rect{layout.toolbar_clr.x - 6 - video_width, 5, video_width, 20};
    } else {
        layout.toolbar_video = {};
    }

    const auto panel_controls = [](Rect panel, std::initializer_list<std::string> labels,
                                   std::vector<Rect>& out) {
        int right = panel.x + panel.width - 8;
        for (const std::string& label : labels) {
            const int width = Canvas::text_width(label, FontRole::MonoSmall) + 8;
            right -= width;
            out.push_back(Rect{right, panel.y + 3, width, 18});
            right -= 4;
        }
    };
    std::vector<Rect> source_controls;
    panel_controls(layout.source, {"OUT", "IN", "OVER", "PIN"}, source_controls);
    layout.source_out = source_controls[0];
    layout.source_in = source_controls[1];
    layout.source_over = source_controls[2];
    layout.source_pin = source_controls[3];
    layout.source_dropdown =
        Rect{layout.source.x + 74, layout.source.y + 3,
             std::max(30, source_controls[3].x - 6 - (layout.source.x + 74)), 18};
    layout.source_gutter = Rect{layout.source.x, layout.source.y + 24, 58,
                                layout.source.height - 24};

    std::vector<Rect> disassembly_controls;
    panel_controls(layout.disassembly, {"OUT", "IN", "OVER"}, disassembly_controls);
    layout.disassembly_out = disassembly_controls[0];
    layout.disassembly_in = disassembly_controls[1];
    layout.disassembly_over = disassembly_controls[2];
    layout.disassembly_gutter = Rect{layout.disassembly.x, layout.disassembly.y + 24,
                                     18, layout.disassembly.height - 24};

    // The MAP/HEX switch stays at the right of the Memory header, clear of the
    // scrollbar strip. The address box takes the room to its left, so the two
    // never overlap at the minimum 800 px window.
    const int map_toggle_width =
        Canvas::text_width("MAP", FontRole::MonoSmall) + 12;
    layout.memory_map_toggle =
        Rect{layout.memory.x + layout.memory.width - map_toggle_width - 16,
             layout.memory.y + 3, map_toggle_width, 18};
    const int address_width = std::clamp(
        layout.memory_map_toggle.x - 6 - (layout.memory.x + 88), 64, 124);
    layout.memory_address =
        Rect{layout.memory.x + 88, layout.memory.y + 3, address_width, 18};

    if (com_visible) {
        int tab_x = layout.com.x + 70;
        const int tab_y = layout.com.y + 3;
        if (display_visible) {
            layout.video_tab_display = Rect{tab_x, tab_y, 58, 18};
            tab_x += 60;
        } else {
            layout.video_tab_display = {};
        }
        // The COM slot keeps its pre-display position whether or not a COM port
        // exists, so every golden captured before the display existed keeps its
        // pixels.
        layout.video_tab_com = Rect{tab_x, tab_y, 46, 18};
        tab_x += 48;
        layout.video_tab_video = Rect{tab_x, tab_y, 52, 18};
        layout.video_pop_out =
            Rect{layout.com.x + layout.com.width - 70, tab_y, 62, 18};
        layout.video_fit =
            Rect{layout.video_pop_out.x - 46, tab_y, 40, 18};
        layout.video_preview =
            Rect{layout.com.x + 1, layout.com.y + 24, layout.com.width - 2,
                 layout.com.height - 25};
        layout.display_preview = layout.video_preview;
    } else {
        layout.video_tab_display = {};
        layout.video_tab_com = {};
        layout.video_tab_video = {};
        layout.video_pop_out = {};
        layout.video_fit = {};
        layout.video_preview = {};
        layout.display_preview = {};
    }

    const int dialog_width = std::min(1000, w - 40);
    const int dialog_height = std::min(760, h - 40);
    layout.settings_dialog = Rect{(w - dialog_width) / 2,
                                  (h - dialog_height) / 2, dialog_width,
                                  dialog_height};
    const int button_height = settings_button_height();
    const int footer_y =
        layout.settings_dialog.y + dialog_height - button_height - 10;
    const auto button_width = [](std::string_view label) {
        return std::max(58, Canvas::text_width(label, FontRole::MonoSmall) + 16);
    };
    int button_x = layout.settings_dialog.x + 12;
    layout.settings_layer =
        Rect{button_x, footer_y, button_width("SAVE: USER") + 10, button_height};
    button_x += layout.settings_layer.width + 8;
    layout.settings_advanced =
        Rect{button_x, footer_y, button_width("ADV: OFF") + 10, button_height};
    int button_right = layout.settings_dialog.x + dialog_width - 12;
    layout.settings_cancel = Rect{button_right - button_width("CANCEL"),
                                  footer_y, button_width("CANCEL"),
                                  button_height};
    button_right -= layout.settings_cancel.width + 8;
    layout.settings_apply_reload =
        Rect{button_right - button_width("APPLY & RELOAD"), footer_y,
             button_width("APPLY & RELOAD"), button_height};
    button_right -= layout.settings_apply_reload.width + 8;
    layout.settings_apply = Rect{button_right - button_width("APPLY"),
                                 footer_y, button_width("APPLY"),
                                 button_height};

    // The startup chooser is a centred card independent of the debugger panels;
    // its controls are fixed here so interaction tests hit-test the layout. The
    // rows it cannot fit at the current window height are simply not drawn or
    // hit-tested: the counts below are the contract for both.
    const int chooser_width =
        std::min(std::max(560, w * 60 / 100), w - 40);
    // The card is as tall as its sections need (up to a modal maximum), so an
    // empty history does not leave half a card of dead space.
    const int chooser_natural_height =
        276 + std::min(chooser_project_count(), kMaxChooserProjects) * 24 +
        (chooser_project_count() == 0 ? 30 : 22) +
        std::min(chooser_recent_count(), kMaxRecentFiles) * 26 + 74 +
        (chooser_message.empty() ? 0 : 36);
    const int chooser_height =
        std::max(360, std::min({620, h - 40,
                                std::max(420, chooser_natural_height)}));
    layout.chooser_panel = Rect{(w - chooser_width) / 2,
                                (h - chooser_height) / 2, chooser_width,
                                chooser_height};
    const int chooser_left = layout.chooser_panel.x + 36;
    const int chooser_inner = chooser_width - 72;
    const int chooser_button_y = layout.chooser_panel.y + 122;
    const int chooser_half = (chooser_inner - 12) / 2;
    layout.chooser_open_project =
        Rect{chooser_left, chooser_button_y, chooser_half, 30};
    layout.chooser_new_project =
        Rect{chooser_left + chooser_half + 12, chooser_button_y,
             chooser_inner - chooser_half - 12, 30};
    layout.chooser_open_image =
        Rect{chooser_left, chooser_button_y + 36, chooser_half, 30};
    layout.chooser_open_source =
        Rect{chooser_left + chooser_half + 12, chooser_button_y + 36,
             chooser_inner - chooser_half - 12, 30};
    layout.chooser_quit =
        Rect{chooser_left, chooser_button_y + 72, 140, 30};
    const int chooser_project_y = layout.chooser_panel.y + 276;
    const int chooser_footer_top =
        layout.chooser_panel.y + chooser_height -
        (chooser_message.empty() ? 56 : 94);
    // The rows fit the space between the fixed top section and the footer. The
    // PROJECTS list keeps the rows it has and RECENT FILES takes what is left: a
    // session list is easier to drop a row from than the project history.
    const int chooser_span =
        std::max(0, chooser_footer_top - chooser_project_y);
    int project_rows =
        std::min(chooser_project_count(), kMaxChooserProjects);
    int project_height = project_rows * 24 + (project_rows == 0 ? 30 : 22);
    if (project_height > chooser_span) {
        project_rows = std::max(0, (chooser_span - 22) / 24);
        project_height = project_rows * 24 + (project_rows == 0 ? 30 : 22);
    }
    const int recent_y = chooser_project_y + project_height;
    layout.chooser_project_count = project_rows;
    for (int index = 0; index < kMaxRecentFiles; ++index) {
        layout.chooser_projects[static_cast<std::size_t>(index)] =
            Rect{chooser_left, chooser_project_y + index * 24, chooser_inner,
                 22};
    }
    layout.chooser_recent_count = std::min(
        {chooser_recent_count(), kMaxRecentFiles,
         std::max(0, (chooser_footer_top - recent_y) / 26)});
    layout.chooser_recent_heading =
        Rect{chooser_left, recent_y - 16, chooser_inner, 14};
    for (int index = 0; index < kMaxRecentFiles; ++index) {
        layout.chooser_recent[static_cast<std::size_t>(index)] =
            Rect{chooser_left, recent_y + index * 26, chooser_inner, 22};
    }

    // The New Project wizard is a modal card centred like the chooser. The
    // per-page rects are computed once; only the row counts depend on the
    // wizard's state, and both the draw path and the hit tests read them.
    const int wizard_width = std::min(std::max(560, w * 52 / 100), w - 80);
    const int wizard_height = std::min(560, h - 80);
    layout.wizard_panel = Rect{(w - wizard_width) / 2,
                               (h - wizard_height) / 2, wizard_width,
                               wizard_height};
    const int wizard_left = layout.wizard_panel.x + 28;
    const int wizard_inner = wizard_width - 56;
    layout.wizard_choose_folder =
        Rect{wizard_left + wizard_inner - 132, layout.wizard_panel.y + 96, 132,
             26};
    layout.wizard_name =
        Rect{wizard_left, layout.wizard_panel.y + 144, wizard_inner, 24};
    layout.wizard_description =
        Rect{wizard_left, layout.wizard_panel.y + 190, wizard_inner, 24};
    const int wizard_source_y = layout.wizard_panel.y + 100;
    for (int index = 0; index < 10; ++index) {
        layout.wizard_source_rows[static_cast<std::size_t>(index)] =
            Rect{wizard_left, wizard_source_y + index * 22, wizard_inner, 20};
    }
    for (int index = 0; index < 3; ++index) {
        layout.wizard_target_checks[static_cast<std::size_t>(index)] =
            Rect{wizard_left, layout.wizard_panel.y + 100 + index * 28,
                 wizard_inner, 24};
    }
    const int wizard_footer_y =
        layout.wizard_panel.y + wizard_height - 42;
    const auto wizard_button = [&](Rect& rect, std::string_view label) {
        const int width = std::max(96, Canvas::text_width(label, FontRole::Ui) + 28);
        rect = Rect{wizard_left + wizard_inner - width, wizard_footer_y, width, 28};
    };
    // Footer order from the right: CANCEL, the primary action, BACK.
    wizard_button(layout.wizard_cancel, "CANCEL");
    const int cancel_left = layout.wizard_cancel.x;
    const int primary_width =
        std::max(96, Canvas::text_width(wizard_primary_label(), FontRole::Ui) + 28);
    layout.wizard_next = Rect{cancel_left - 12 - primary_width, wizard_footer_y,
                              primary_width, 28};
    layout.wizard_back = Rect{layout.wizard_next.x - 12 - 96, wizard_footer_y,
                              96, 28};
    layout.wizard_source_count = static_cast<int>(wizard.sources.size());
    layout.wizard_source_count = std::min(
        layout.wizard_source_count,
        std::max(0, (wizard_footer_y - 44 - wizard_source_y) / 22));
    // The row rectangles are a fixed-size array; the visible row count must be
    // clamped to it or a large folder overruns the array during draw/hit.
    layout.wizard_source_count = std::min(
        layout.wizard_source_count,
        static_cast<int>(layout.wizard_source_rows.size()));
    const int max_source_scroll = std::max(
        0, static_cast<int>(wizard.sources.size()) - layout.wizard_source_count);
    wizard.source_scroll = std::min(std::max(0, wizard.source_scroll),
                                    max_source_scroll);

    // The project manager editor is a modal card like the wizard. Its tab strip
    // and action buttons are fixed; the content rows are the active tab's rows,
    // and both the draw path and the hit tests read the same count.
    const int editor_width = std::min(1040, w - 40);
    const int editor_height = std::min(720, h - 40);
    layout.project_editor_panel =
        Rect{(w - editor_width) / 2, (h - editor_height) / 2, editor_width,
             editor_height};
    const int editor_left = layout.project_editor_panel.x + 28;
    const int editor_inner = editor_width - 56;
    const std::array<std::string_view, 5> editor_tab_labels{
        "GENERAL", "SOURCES", "TARGETS", "LIBRARIES", "BUILD"};
    int editor_tab_x = editor_left;
    for (std::size_t index = 0; index < editor_tab_labels.size(); ++index) {
        const int tab_width =
            Canvas::text_width(editor_tab_labels[index], FontRole::MonoSmall) +
            24;
        layout.project_editor_tabs[index] =
            Rect{editor_tab_x, layout.project_editor_panel.y + 78, tab_width,
                 26};
        editor_tab_x += tab_width + 4;
    }
    layout.project_editor_content =
        Rect{editor_left, layout.project_editor_panel.y + 108, editor_inner,
             editor_height - 164};
    // The row origin depends on the tab: General/Sources/Targets keep a section
    // label or action strip above their rows; Libraries and Build are lists.
    int editor_row_y = layout.project_editor_panel.y + 118;
    int editor_row_step = 26;
    switch (editor.tab) {
    case 1:
        editor_row_y = layout.project_editor_panel.y + 148;
        editor_row_step = 22;
        break;
    case 2:
        editor_row_y = layout.project_editor_panel.y + 210;
        editor_row_step = 22;
        break;
    case 3:
        editor_row_y = layout.project_editor_panel.y + 126;
        editor_row_step = 22;
        break;
    case 4:
        editor_row_y = layout.project_editor_panel.y + 166;
        editor_row_step = 22;
        break;
    default:
        break;
    }
    if (editor.tab == 2) {
        // The source-override selection and scroll window follow the draft, so
        // clamp them before the rows are read (another tab or a target toggle
        // can have changed the lists since the last layout).
        clamp_target_source_state();
    }
    const std::vector<std::string> editor_content_rows = editor_rows();
    // The TARGETS tab owns the larger rectangle array (its fixed bands plus the
    // source-override window); every other tab keeps the historical row window.
    const std::size_t editor_row_slots = editor.tab == 2 ? 24U : 16U;
    layout.project_editor_row_count = std::min<int>(
        static_cast<int>(editor_content_rows.size()),
        static_cast<int>(std::min(editor_row_slots,
                                  layout.project_editor_rows.size())));
    if (editor.tab == 2) {
        // The TARGETS tab has three fixed bands: target check rows, override
        // rows, then the source-override strip and its rows. `editor_rows()`
        // already limits the source rows to the window that fits, so the only
        // cap here is the rectangle array's size.
        const int override_y = layout.project_editor_panel.y + 218;
        const int source_y = layout.project_editor_panel.y + 422;
        for (int index = 0; index < layout.project_editor_row_count; ++index) {
            const int y = index < 3
                              ? layout.project_editor_panel.y + 114 + index * 28
                              : (index < 10
                                     ? override_y + (index - 3) * 22
                                     : source_y + (index - 10) * 22);
            layout.project_editor_rows[static_cast<std::size_t>(index)] =
                Rect{editor_left, y, editor_inner, index < 3 ? 24 : 20};
        }
    } else {
        layout.project_editor_row_count =
            std::min(layout.project_editor_row_count,
                     std::max(0, (layout.project_editor_panel.y + editor_height -
                                  50 - editor_row_y) /
                                     editor_row_step));
        for (int index = 0; index < layout.project_editor_row_count; ++index) {
            layout.project_editor_rows[static_cast<std::size_t>(index)] =
                Rect{editor_left, editor_row_y + index * editor_row_step,
                     editor_inner, editor_row_step - 2};
        }
    }
    if (editor.tab == 2) {
        // The enable checkbox is the small left-hand zone of each target row;
        // clicking the rest of the row selects that target's override profile.
        // The full row stays in `project_editor_rows` for the row highlight.
        for (int index = 0; index < 3; ++index) {
            layout.project_editor_target_checks[static_cast<std::size_t>(index)] =
                Rect{editor_left, layout.project_editor_panel.y + 114 +
                                      index * 28,
                     26, 24};
            layout.project_editor_rows[static_cast<std::size_t>(index)] =
                Rect{editor_left, layout.project_editor_panel.y + 114 +
                                      index * 28,
                     editor_inner, 24};
        }
    } else {
        for (Rect& check : layout.project_editor_target_checks) {
            check = Rect{};
        }
    }
    const auto editor_button = [](Rect& rect, int x, int y,
                                  std::string_view label) {
        const int width =
            std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
        rect = Rect{x, y, width, 24};
        return width;
    };
    int editor_x = editor_left;
    if (editor.tab == 1) {
        editor_x += editor_button(layout.project_editor_add_files, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "ADD FILES") + 8;
        editor_x += editor_button(layout.project_editor_add_folder, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "ADD FOLDER") + 8;
        editor_x += editor_button(layout.project_editor_remove, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "REMOVE") + 8;
        editor_x += editor_button(layout.project_editor_move_up, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "MOVE UP") + 8;
        editor_x += editor_button(layout.project_editor_move_down, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "MOVE DOWN") + 8;
    } else {
        layout.project_editor_add_files = Rect{};
        layout.project_editor_add_folder = Rect{};
        layout.project_editor_remove = Rect{};
        layout.project_editor_move_up = Rect{};
        layout.project_editor_move_down = Rect{};
    }
    if (editor.tab == 2 && editor_profile() != nullptr) {
        // The source-override actions edit only the selected target's profile;
        // the strip sits above its rows and is absent without an enabled target.
        const int y = layout.project_editor_panel.y + 394;
        int source_x = editor_left;
        source_x += editor_button(layout.project_editor_target_add_file,
                                  source_x, y, "ADD FILE") +
                    8;
        source_x += editor_button(layout.project_editor_target_add_folder,
                                  source_x, y, "ADD FOLDER") +
                    8;
        source_x += editor_button(layout.project_editor_target_remove, source_x,
                                  y, "REMOVE") +
                    8;
        source_x += editor_button(layout.project_editor_target_move_up,
                                  source_x, y, "MOVE UP") +
                    8;
        source_x += editor_button(layout.project_editor_target_move_down,
                                  source_x, y, "MOVE DOWN") +
                    8;
        source_x += editor_button(layout.project_editor_target_exclude,
                                  source_x, y, "EXCLUDE") +
                    8;
        editor_button(layout.project_editor_target_include, source_x, y,
                      "INCLUDE");
    } else {
        layout.project_editor_target_add_file = Rect{};
        layout.project_editor_target_add_folder = Rect{};
        layout.project_editor_target_remove = Rect{};
        layout.project_editor_target_move_up = Rect{};
        layout.project_editor_target_move_down = Rect{};
        layout.project_editor_target_exclude = Rect{};
        layout.project_editor_target_include = Rect{};
    }
    if (editor.tab == 4) {
        editor_x += editor_button(layout.project_editor_build, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "BUILD") + 8;
        editor_x += editor_button(layout.project_editor_build_all, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "BUILD ALL") + 8;
        editor_x += editor_button(layout.project_editor_clean, editor_x,
                                  layout.project_editor_panel.y + 114,
                                  "CLEAN") + 8;
        if (editor.draft.build.has_value()) {
            editor_button(layout.project_editor_external, editor_x,
                          layout.project_editor_panel.y + 114,
                          "EXTERNAL BUILD");
            editor_x = layout.project_editor_external.x +
                       layout.project_editor_external.width + 8;
        } else {
            layout.project_editor_external = Rect{};
        }
        if (!editor.build_log.empty()) {
            editor_button(layout.project_editor_log_button, editor_x,
                          layout.project_editor_panel.y + 114, "LOG");
        } else {
            layout.project_editor_log_button = Rect{};
        }
    } else {
        layout.project_editor_build = Rect{};
        layout.project_editor_build_all = Rect{};
        layout.project_editor_clean = Rect{};
        layout.project_editor_external = Rect{};
        layout.project_editor_log_button = Rect{};
    }
    if (editor.build_log_open) {
        const int log_width = std::min(1000, w - 40);
        const int log_height = std::min(680, h - 40);
        layout.project_editor_log_panel =
            Rect{(w - log_width) / 2, (h - log_height) / 2, log_width,
                 log_height};
        layout.project_editor_log_content =
            Rect{layout.project_editor_log_panel.x + 18,
                 layout.project_editor_log_panel.y + 42,
                 log_width - 36, log_height - 100};
        const int log_footer =
            layout.project_editor_log_panel.y + log_height - 38;
        editor_button(layout.project_editor_log_close,
                      layout.project_editor_log_panel.x + log_width - 18 - 84,
                      log_footer, "CLOSE");
        editor_button(layout.project_editor_log_copy,
                      layout.project_editor_log_close.x - 8 - 84, log_footer,
                      "COPY");
    } else {
        layout.project_editor_log_panel = Rect{};
        layout.project_editor_log_content = Rect{};
        layout.project_editor_log_copy = Rect{};
        layout.project_editor_log_close = Rect{};
    }
    // The BUILD ERROR popup is the single-source analogue of the editor's log
    // overlay: the same card metrics keep the two read-only diagnostic views
    // consistent, and the text area is where the word-wrapped output scrolls.
    if (build_error_open) {
        const int error_width = std::min(1000, w - 40);
        const int error_height = std::min(680, h - 40);
        layout.build_error_panel =
            Rect{(w - error_width) / 2, (h - error_height) / 2, error_width,
                 error_height};
        layout.build_error_content =
            Rect{layout.build_error_panel.x + 18,
                 layout.build_error_panel.y + 42, error_width - 36,
                 error_height - 100};
        const int error_footer =
            layout.build_error_panel.y + error_height - 38;
        editor_button(layout.build_error_close,
                      layout.build_error_panel.x + error_width - 18 - 84,
                      error_footer, "CLOSE");
        editor_button(layout.build_error_copy,
                      layout.build_error_close.x - 8 - 84, error_footer,
                      "COPY");
    } else {
        layout.build_error_panel = Rect{};
        layout.build_error_content = Rect{};
        layout.build_error_copy = Rect{};
        layout.build_error_close = Rect{};
    }
    const int editor_footer_y =
        layout.project_editor_panel.y + editor_height - 44;
    int editor_right = layout.project_editor_panel.x + editor_width - 28;
    const auto editor_footer_button = [&](Rect& rect, std::string_view label) {
        const int width =
            std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
        editor_right -= width;
        rect = Rect{editor_right, editor_footer_y, width, 28};
        editor_right -= 10;
    };
    editor_footer_button(layout.project_editor_cancel, "CANCEL");
    editor_footer_button(layout.project_editor_debug, "DEBUG");
    editor_footer_button(layout.project_editor_save_as, "SAVE AS");
    editor_footer_button(layout.project_editor_save, "SAVE");

    // The dirty-close confirmation is a smaller card centred over the editor.
    const int confirm_width = std::min(520, editor_width - 80);
    const int confirm_height = 168;
    layout.project_editor_confirm_panel =
        Rect{(w - confirm_width) / 2, (h - confirm_height) / 2, confirm_width,
             confirm_height};
    int confirm_right = layout.project_editor_confirm_panel.x + confirm_width - 24;
    const int confirm_y = layout.project_editor_confirm_panel.y + confirm_height - 48;
    const auto confirm_button = [&](Rect& rect, std::string_view label) {
        const int width =
            std::max(90, Canvas::text_width(label, FontRole::MonoSmall) + 20);
        confirm_right -= width;
        rect = Rect{confirm_right, confirm_y, width, 28};
        confirm_right -= 10;
    };
    confirm_button(layout.project_editor_confirm_cancel, "CANCEL");
    confirm_button(layout.project_editor_confirm_discard, "DISCARD");
    confirm_button(layout.project_editor_confirm_save, "SAVE");

    // The external-build confirmation card shows the expanded argv before
    // anything runs; it is wider than the dirty-close card so one argv array
    // fits on a few lines.
    const int external_width = std::min(760, editor_width - 80);
    const int external_height = 260;
    layout.project_editor_external_panel =
        Rect{(w - external_width) / 2, (h - external_height) / 2,
             external_width, external_height};
    int external_right =
        layout.project_editor_external_panel.x + external_width - 24;
    const int external_y =
        layout.project_editor_external_panel.y + external_height - 48;
    const auto external_button = [&](Rect& rect, std::string_view label) {
        const int width =
            std::max(110, Canvas::text_width(label, FontRole::MonoSmall) + 24);
        external_right -= width;
        rect = Rect{external_right, external_y, width, 28};
        external_right -= 10;
    };
    external_button(layout.project_editor_external_cancel, "CANCEL");
    external_button(layout.project_editor_external_trust, "TRUST & RUN");

    // The LOAD/OPEN confirmation is the same card for a project the user opened
    // through LOAD/OPEN; it is not tied to the editor, so it is centred over
    // whatever owns the screen (the startup chooser or the debugger).
    const int load_confirm_width = std::min(760, w - 80);
    const int load_confirm_height = 260;
    layout.load_confirm_panel =
        Rect{(w - load_confirm_width) / 2, (h - load_confirm_height) / 2,
             load_confirm_width, load_confirm_height};
    int load_confirm_right =
        layout.load_confirm_panel.x + load_confirm_width - 24;
    const int load_confirm_y =
        layout.load_confirm_panel.y + load_confirm_height - 48;
    const auto load_confirm_button = [&](Rect& rect, std::string_view label) {
        const int width =
            std::max(110, Canvas::text_width(label, FontRole::MonoSmall) + 24);
        load_confirm_right -= width;
        rect = Rect{load_confirm_right, load_confirm_y, width, 28};
        load_confirm_right -= 10;
    };
    load_confirm_button(layout.load_confirm_cancel, "CANCEL");
    load_confirm_button(layout.load_confirm_trust, "TRUST & RUN");

    popup_rect = Rect{(w - 360) / 2, (h - 120) / 2, 360, 120};
    clamp_scrolls();
}

Rect DebuggerSurface::Impl::panel_rect(SurfacePanel panel) const {
    switch (panel) {
    case SurfacePanel::Source: return layout.source;
    case SurfacePanel::Disassembly: return layout.disassembly;
    case SurfacePanel::State: return layout.state;
    case SurfacePanel::Memory: return layout.memory;
    case SurfacePanel::Variables: return layout.variables;
    case SurfacePanel::Breakpoints: return layout.breakpoints;
    case SurfacePanel::CallStack: return layout.call_stack;
    case SurfacePanel::Com: return layout.com;
    case SurfacePanel::None: return {};
    }
    return {};
}

SurfacePanel DebuggerSurface::Impl::panel_at(int x, int y) const {
    const std::array<SurfacePanel, 8> panels{
        SurfacePanel::Source,      SurfacePanel::Disassembly,
        SurfacePanel::State,       SurfacePanel::Memory,
        SurfacePanel::Variables,   SurfacePanel::Breakpoints,
        SurfacePanel::CallStack,   SurfacePanel::Com,
    };
    for (SurfacePanel panel : panels) {
        if (panel_rect(panel).contains(x, y)) {
            return panel;
        }
    }
    return SurfacePanel::None;
}

DebuggerSurface::Impl::ScrollState& DebuggerSurface::Impl::scroll_state(
    SurfacePanel panel) {
    return scrolls[static_cast<std::size_t>(panel_index(panel))];
}

const DebuggerSurface::Impl::ScrollState& DebuggerSurface::Impl::scroll_state(
    SurfacePanel panel) const {
    return scrolls[static_cast<std::size_t>(panel_index(panel))];
}

int DebuggerSurface::Impl::panel_rows(SurfacePanel panel) const {
    if (panel == SurfacePanel::State) {
        // Several rows (the flag strip) can share one visual line.
        int lines = 0;
        int previous_y = -1;
        for (const StateRow& row : state_rows()) {
            if (row.rect.y != previous_y) {
                ++lines;
                previous_y = row.rect.y;
            }
        }
        return lines;
    }
    if (panel == SurfacePanel::Variables) {
        return static_cast<int>(variable_rows().size());
    }
    if (panel == SurfacePanel::Breakpoints) {
        return std::max(1, static_cast<int>(session->breakpoints().size()));
    }
    if (panel == SurfacePanel::CallStack) {
        return std::max(1, static_cast<int>(session->call_stack().size()));
    }
    if (panel == SurfacePanel::Disassembly) {
        return disasm_entries.empty() ? 32
                                      : static_cast<int>(disasm_entries.size());
    }
    if (panel == SurfacePanel::Source) {
        // The SOURCE pane already owns its text; count it rather than returning
        // (and copying) the whole file just to read a size.
        return static_cast<int>(source_state.text.size());
    }
    if (panel == SurfacePanel::Com) {
        // Mirrors lines_for(): the tail tab placeholders are one row, and the
        // console body is the scrollback plus a non-empty pending line (or the
        // always-present empty line when the scrollback is empty).
        if (display_tab || video_tab) {
            return 1;
        }
        return static_cast<int>(
            com_lines.size() +
            ((!com_current.empty() || com_lines.empty()) ? 1U : 0U));
    }
    return static_cast<int>(lines_for(panel).size());
}

// A stable 64-bit digest of the code window, used only as a cache key. The
// readable/unreadable flag of each chunk is folded in so a page that becomes
// mapped (or disappears) changes the key even when the bytes read as zero.
std::uint64_t DebuggerSurface::Impl::disassembly_code_digest(
    std::uint64_t begin, std::uint64_t end) const {
    std::uint64_t digest = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t kChunk = 256;
    std::array<std::uint8_t, static_cast<std::size_t>(kChunk)> buffer{};
    std::uint64_t address = begin;
    const auto fold = [&digest](std::uint8_t byte) {
        digest ^= byte;
        digest *= 0x100000001b3ULL;
    };
    while (address < end) {
        const std::size_t count = static_cast<std::size_t>(
            std::min<std::uint64_t>(kChunk, end - address));
        buffer.fill(0);
        const bool readable = session->read_memory(
            address, std::span<std::uint8_t>(buffer.data(), count));
        fold(readable ? std::uint8_t{0x01} : std::uint8_t{0x00});
        for (std::size_t index = 0; index < count; ++index) {
            fold(buffer[index]);
        }
        address += count;
    }
    return digest;
}

void DebuggerSurface::Impl::refresh_disassembly() {
    if (!program.loaded) {
        if (disasm_cache.valid || !disasm_entries.empty()) {
            disasm_entries.clear();
            disasm_rows.clear();
            disasm_cache = DisasmCacheKey{};
        }
        disasm_base = 0;
        return;
    }
    const TargetLayout& target = session->layout();
    const std::uint64_t alignment =
        std::max(1U, target.instruction_alignment);
    const bool variable = target.variable_instruction_length;
    const std::uint64_t pc = session->pc();
    constexpr std::uint64_t kDisasmWindowBytes = 512;

    // Fixed-width instructions need no boundary search: place the current
    // instruction in the middle of a 512-byte window. Variable-width
    // instructions are decoded from the function start so every row is a real
    // instruction boundary, and the window extends 512 bytes past the PC.
    std::uint64_t anchor = pc;
    if (!variable) {
        const std::uint64_t half = kDisasmWindowBytes / 2;
        anchor = pc > half ? pc - half : 0;
        anchor -= anchor % alignment;
    } else if (const FunctionInfo* function = session->function_at(pc)) {
        anchor = function->begin;
    }
    const std::uint64_t target_end = variable
                                         ? pc + kDisasmWindowBytes
                                         : anchor + kDisasmWindowBytes;

    // Idle frames ask for the same window over and over. Re-decoding it (and
    // rebuilding every instruction's comment strings) is the frame's single
    // largest avoidable cost, so a window is decoded again only when the PC, the
    // decode geometry, the program, or the code bytes actually change. The
    // digest extends a few bytes past the window so the bytes an instruction at
    // the window's edge reads are part of the key too.
    constexpr std::uint64_t kInstructionGuard = 8;
    const std::uint64_t digest =
        disassembly_code_digest(anchor, target_end + kInstructionGuard);
    if (disasm_cache.valid && disasm_cache.loaded == program.loaded &&
        disasm_cache.pc == pc && disasm_cache.anchor == anchor &&
        disasm_cache.end == target_end &&
        disasm_cache.alignment == alignment &&
        disasm_cache.variable == variable && disasm_cache.digest == digest) {
        return;
    }
    disasm_cache = DisasmCacheKey{true, program.loaded, pc, anchor, target_end,
                                  digest, static_cast<unsigned>(alignment),
                                  variable};
    disasm_base = anchor;
    disasm_entries.clear();
    disasm_rows.clear();
    std::uint64_t address = anchor;
    std::uint64_t bytes = 0;
    int safety = 0;
    while (address < target_end && safety < 8192) {
        ++safety;
        DisasmEntry entry;
        entry.address = address;
        entry.valid = session->disassemble(address, entry.instruction);
        if (entry.valid) {
            entry.instruction.comment =
                instruction_comment(session->info(), entry.instruction);
            if (!entry.instruction.comment.empty() && entry.instruction.help.empty()) {
                entry.instruction.help = entry.instruction.comment;
            }
        }
        std::uint64_t advance =
            variable && entry.valid && entry.instruction.length != 0
                ? entry.instruction.length
                : alignment;
        if (advance == 0) {
            advance = 1;
        }
        disasm_rows.push_back(address);
        disasm_entries.push_back(std::move(entry));
        bytes += advance;
        address += advance;
        if (!variable && bytes >= kDisasmWindowBytes) {
            break;
        }
    }
}

std::uint64_t DebuggerSurface::Impl::disasm_address_at(int viewport_row) const {
    update_scroll(SurfacePanel::Disassembly);
    const int index = scroll_state(SurfacePanel::Disassembly).offset + viewport_row;
    if (index < 0 || static_cast<std::size_t>(index) >= disasm_entries.size()) {
        return 0;
    }
    return disasm_entries[static_cast<std::size_t>(index)].address;
}

void DebuggerSurface::Impl::update_scroll(SurfacePanel panel) const {
    if (panel == SurfacePanel::None) {
        return;
    }
    update_scroll(panel, panel_rows(panel));
}

void DebuggerSurface::Impl::update_scroll(SurfacePanel panel, int content) const {
    if (panel == SurfacePanel::None) {
        return;
    }
    const Rect rect = panel_rect(panel);
    if (rect.empty()) {
        return;
    }
    ScrollState& state = const_cast<Impl*>(this)->scroll_state(panel);
    state.content = content;
    // The hex dump uses one line per 16 bytes, so its rows are taller than the
    // state panel's; the MAP view uses the compact row height instead.
    const bool hex_dump = panel == SurfacePanel::Memory && !memory_map_view;
    const int line_step = hex_dump ? 20 : row_height();
    state.visible = std::max(1, (rect.height - ui::theme::kPanelHeaderHeight - 8) /
                                    line_step);
    const int max_offset = std::max(0, state.content - state.visible);
    state.offset = std::clamp(state.offset, 0, max_offset);
    state.track = Rect{rect.x + rect.width - 10,
                       rect.y + ui::theme::kPanelHeaderHeight + 2, 7,
                       std::max(1, rect.height - ui::theme::kPanelHeaderHeight - 6)};
    if (state.content > state.visible && max_offset > 0) {
        const int thumb_height =
            std::clamp(state.track.height * state.visible / state.content, 18,
                       state.track.height);
        const int thumb_y =
            state.track.y + (state.track.height - thumb_height) * state.offset /
                                max_offset;
        state.thumb = Rect{state.track.x, thumb_y, state.track.width, thumb_height};
    } else {
        state.thumb = state.track;
    }
}

void DebuggerSurface::Impl::clamp_scrolls() const {
    for (int index = 0; index < kPanelCount; ++index) {
        update_scroll(static_cast<SurfacePanel>(index));
    }
}

void DebuggerSurface::Impl::scroll_click(SurfacePanel panel, int x, int y) {
    update_scroll(panel);
    ScrollState& state = scroll_state(panel);
    if (state.content <= state.visible) {
        return;
    }
    if (state.thumb.contains(x, y)) {
        state.dragging = true;
        state.drag_origin_y = y;
        state.drag_offset = state.offset;
        state.autoscroll = false;
        return;
    }
    if (state.track.contains(x, y)) {
        state.offset += y < state.thumb.y ? -state.visible : state.visible;
        state.offset = ui::clamp_scroll(state.offset, state.content, state.visible);
        state.autoscroll = false;
    }
}

void DebuggerSurface::Impl::scroll_drag(SurfacePanel panel, int y) const {
    ScrollState& state = const_cast<Impl*>(this)->scroll_state(panel);
    if (!state.dragging) {
        return;
    }
    const int max_offset = std::max(0, state.content - state.visible);
    state.offset = ui::scroll_offset_for_drag(
        state.drag_offset, state.drag_origin_y, y, max_offset,
        state.track.height - state.thumb.height);
    state.autoscroll = state.offset == max_offset;
}

void DebuggerSurface::Impl::load_source(int index) {
    source_state.index = index;
    source_state.text.clear();
    const std::vector<SourceFile>& sources = session->info().sources;
    if (!program.loaded) {
        source_state.text.push_back("(no program loaded)");
        source_state.loaded_id = 0xFFFFFFFFU;
        return;
    }
    if (index < 0 || index >= static_cast<int>(sources.size())) {
        source_state.text.push_back("(no source)");
        source_state.loaded_id = 0xFFFFFFFFU;
        return;
    }
    const SourceFile& source = sources[static_cast<std::size_t>(index)];
    source_state.loaded_id = source.id;
    if (const auto cached = source_cache.find(source.id);
        cached != source_cache.end()) {
        source_state.text = cached->second;
        return;
    }
    // Binary mode plus an explicit CR strip: the text-mode C runtime already
    // removes CR on Windows but not on Linux, which made the same source render
    // differently from a CRLF and an LF checkout. Reading raw and folding the
    // line ending here is host-independent (source_text.h).
    std::ifstream input(host_path(source.path), std::ios::binary);
    if (!input) {
        source_state.text.push_back("(source not found: " + host_path(source.path) +
                                    ")");
        return;
    }
    std::string line;
    while (std::getline(input, line)) {
        strip_source_line_cr(line);
        source_state.text.push_back(line);
    }
    if (source_state.text.empty()) {
        source_state.text.push_back("(empty source)");
    }
    source_cache[source.id] = source_state.text;
}

void DebuggerSurface::Impl::sync_source() {
    if (!program.loaded) {
        return;
    }
    if (source_state.pinned) {
        if (!source_state.pinned_by_menu || session->pc() == source_state.pinned_pc) {
            return;
        }
        // The source-list selection was a preview: execution moved, so follow
        // the PC again unless the user pressed PIN to hold the file.
        source_state.pinned = false;
        source_state.pinned_by_menu = false;
    }
    const LineInfo* line = session->line_at(session->pc());
    if (line == nullptr) {
        return;
    }
    const std::vector<SourceFile>& sources = session->info().sources;
    for (std::size_t index = 0; index < sources.size(); ++index) {
        if (sources[index].id == line->source) {
            if (source_state.loaded_id != line->source) {
                load_source(static_cast<int>(index));
            }
            source_state.index = static_cast<int>(index);
            return;
        }
    }
}

const SourceFile* DebuggerSurface::Impl::current_source() const {
    const std::vector<SourceFile>& sources = session->info().sources;
    if (source_state.index < 0 ||
        source_state.index >= static_cast<int>(sources.size())) {
        return nullptr;
    }
    return &sources[static_cast<std::size_t>(source_state.index)];
}

std::string DebuggerSurface::Impl::register_text(const RegisterDef& def,
                                                 const ScalarValue& value) const {
    const unsigned bits = std::max(1U, def.bits);
    char buffer[64] = {};
    switch (def.format) {
    case ValueFormat::Hex: {
        const unsigned digits = std::clamp((bits + 3U) / 4U, 1U, 16U);
        std::snprintf(buffer, sizeof(buffer), "%0*llX", static_cast<int>(digits),
                      static_cast<unsigned long long>(value.bits));
        return buffer;
    }
    case ValueFormat::Unsigned:
        std::snprintf(buffer, sizeof(buffer), "%llu",
                      static_cast<unsigned long long>(value.bits));
        return buffer;
    case ValueFormat::Signed:
        std::snprintf(buffer, sizeof(buffer), "%lld",
                      static_cast<long long>(value.bits));
        return buffer;
    case ValueFormat::Float32: {
        const float number = std::bit_cast<float>(static_cast<std::uint32_t>(value.bits));
        std::snprintf(buffer, sizeof(buffer), "%g", static_cast<double>(number));
        return buffer;
    }
    case ValueFormat::Float64: {
        const double number = std::bit_cast<double>(value.bits);
        std::snprintf(buffer, sizeof(buffer), "%g", number);
        return buffer;
    }
    case ValueFormat::Char: {
        const char ch = static_cast<char>(value.bits & 0xFFU);
        std::snprintf(buffer, sizeof(buffer), "'%c'", ch >= 32 ? ch : '?');
        return buffer;
    }
    case ValueFormat::Bool:
        return value.bits != 0 ? "true" : "false";
    }
    return buffer;
}

void DebuggerSurface::Impl::toggle_line_breakpoint(std::string_view file, int line) {
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (breakpoint.has_line && breakpoint.file == file &&
            breakpoint.line == line) {
            session->remove_breakpoint(breakpoint.id);
            return;
        }
    }
    session->add_line_breakpoint(file, line);
}

void DebuggerSurface::Impl::toggle_address_breakpoint(std::uint64_t address) {
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (!breakpoint.has_line && breakpoint.address == address) {
            session->remove_breakpoint(breakpoint.id);
            return;
        }
    }
    session->add_address_breakpoint(address);
}

// F9: the PC's current source line. An existing line breakpoint changes its
// enabled state, because "toggle" means a breakpoint stays set but inactive
// rather than disappearing; with none set, F9 sets one. A PC with no line
// mapping has nothing to attach a breakpoint to, so the key is a no-op there
// rather than an error.
void DebuggerSurface::Impl::toggle_current_line_breakpoint() {
    const LineInfo* line = session->line_at(session->pc());
    if (line == nullptr) {
        return;
    }
    const SourceFile* source = nullptr;
    for (const SourceFile& candidate : session->info().sources) {
        if (candidate.id == line->source) {
            source = &candidate;
            break;
        }
    }
    if (source == nullptr) {
        return;
    }
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (breakpoint.has_line && breakpoint.file == source->path &&
            breakpoint.line == static_cast<int>(line->line)) {
            session->set_breakpoint_enabled(breakpoint.id, !breakpoint.enabled);
            return;
        }
    }
    session->add_line_breakpoint(source->path, static_cast<int>(line->line));
}

bool DebuggerSurface::Impl::line_breakpoint_resolved(
    const BreakpointView& breakpoint) const {
    if (!breakpoint.has_line) {
        return true;
    }
    std::uint32_t source_id = 0;
    bool found = false;
    for (const SourceFile& candidate : session->info().sources) {
        if (candidate.path == breakpoint.file) {
            source_id = candidate.id;
            found = true;
            break;
        }
    }
    if (!found) {
        return false;
    }
    for (const LineInfo& line : session->info().lines) {
        if (line.source == source_id &&
            static_cast<int>(line.line) == breakpoint.line) {
            return true;
        }
    }
    return false;
}

void DebuggerSurface::Impl::begin_run() {
    // RUN from a breakpoint stop must execute the breakpoint instruction once;
    // otherwise the first slice immediately reports the same breakpoint again.
    session->resume_over_current_breakpoint();
    last_stop_known = false;
    load_notice.clear();
    run_limit_remaining = 0;
    run_limit_active = false;
    if (host == nullptr) {
        return;
    }
    const SettingsSnapshot live = host->settings_values();
    const auto found = live.values.find("dbg.instruction_limit");
    if (found != live.values.end()) {
        if (const auto* value = std::get_if<std::int64_t>(&found->second)) {
            if (*value > 0) {
                run_limit_remaining = *value;
                run_limit_active = true;
            }
        }
    }
}

void DebuggerSurface::Impl::note_stop(const StopResult& result) {
    last_stop_kind = result.kind;
    last_stop_message = result.message;
    last_stop_known = true;
    // A step or run resumes following after a manual scroll, and keeps the
    // current instruction inside the disassembly window's 20%-80% band.
    scroll_state(SurfacePanel::Source).autoscroll = true;
    scroll_state(SurfacePanel::Disassembly).autoscroll = true;
}

void DebuggerSurface::Impl::step_and_note(StepMode mode) {
    running = false;
    // Stepping supersedes a load's target notice; the stop reason replaces it.
    load_notice.clear();
    session->resume_over_current_breakpoint();
    note_stop(session->step(mode));
}

std::vector<std::string> DebuggerSurface::Impl::source_lines() const {
    return source_state.text;
}

std::vector<std::string> DebuggerSurface::Impl::memory_lines() const {
    if (!program.loaded) {
        return {"(no memory)"};
    }
    const TargetLayout& target = session->layout();
    std::uint64_t base = memory_base;
    if (base == 0 && !target.memory.empty()) {
        base = target.memory.front().base;
    }

    std::vector<std::string> lines;
    lines.reserve(16);
    for (int row = 0; row < 16; ++row) {
        const std::uint64_t address =
            base + static_cast<std::uint64_t>(row) * 8U;
        std::array<std::uint8_t, 8> bytes{};
        const bool readable = session->read_memory(address, bytes);
        std::string line = hex_value(address, target.address_bits) + "  ";
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            if (readable) {
                char buffer[4] = {};
                std::snprintf(buffer, sizeof(buffer), "%02X ",
                              static_cast<unsigned>(bytes[index]));
                line += buffer;
            } else {
                line += "?? ";
            }
        }
        line += ' ';
        for (std::uint8_t byte : bytes) {
            if (readable && byte >= 32 && byte < 127) {
                line.push_back(static_cast<char>(byte));
            } else {
                line.push_back('.');
            }
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

std::vector<std::string> DebuggerSurface::Impl::lines_for(
    SurfacePanel panel) const {
    switch (panel) {
    case SurfacePanel::Source: return source_lines();
    case SurfacePanel::Disassembly: return {};
    case SurfacePanel::Memory:
        return memory_map_view ? memory_map_lines() : memory_lines();
    case SurfacePanel::Variables:
        return program.loaded ? std::vector<std::string>{"(no debug information)"}
                              : std::vector<std::string>{"(no variables)"};
    case SurfacePanel::Breakpoints:
        return {"(no breakpoints)"};
    case SurfacePanel::CallStack:
        return program.loaded ? std::vector<std::string>{"(no stack frames)"}
                              : std::vector<std::string>{"(no call stack)"};
    case SurfacePanel::Com:
        if (display_tab) {
            return {"(display)"};
        }
        return video_tab ? std::vector<std::string>{"(no video frame)"}
                         : com_display_lines();
    case SurfacePanel::State:
    case SurfacePanel::None:
        return {};
    }
    return {};
}

int DebuggerSurface::Impl::memory_byte_prefix_width() const {
    const unsigned bits = session->layout().address_bits;
    return Canvas::text_width(hex_value(0, bits) + "  ", FontRole::MonoSmall);
}

int DebuggerSurface::Impl::memory_byte_cell_width() const {
    return std::max(1, Canvas::text_width("00 ", FontRole::MonoSmall));
}

std::vector<DebuggerSurface::Impl::VarRow>
DebuggerSurface::Impl::variable_rows() const {
    std::vector<VarRow> rows;
    int row = 0;
    int y = layout.variables.y + ui::theme::kPanelHeaderHeight + 4;
    const int content_width = layout.variables.width - 16;
    const auto add = [&](VarRow value) {
        value.row = row;
        value.rect = Rect{layout.variables.x + 8, y, content_width, row_height()};
        rows.push_back(std::move(value));
        y += row_height();
        ++row;
    };

    const std::vector<VariableView> locals = session->locals(selected_frame);
    const std::vector<VariableView> globals = session->globals();
    add(VarRow{0, row, {}, "", "LOCALS (" + std::to_string(locals.size()) + ")",
               {}, false, false, true, false, {}, {}, false});
    if (locals.empty()) {
        add(VarRow{1, row, {}, "", "(no locals)", {}, false, false, false, false,
                   {}, {}, false});
    }

    std::function<void(const VariableView&, int, bool, const std::string&)> append;
    append = [&](const VariableView& variable, int depth, bool global,
                 const std::string& parent) {
        if (depth > 6) {
            return;
        }
        const std::string key = parent + variable.name;
        VarRow value;
        value.depth = depth;
        value.key = key;
        value.text = variable.name + " = " + variable.value;
        if (!variable.location_text.empty()) {
            value.text += "  " + variable.location_text;
        }
        value.value = variable.value;
        value.expandable = variable.has_children;
        value.expanded = expanded.count(key) != 0;
        value.global = global;
        value.variable = variable;
        add(std::move(value));
        if (!value.expandable || !value.expanded) {
            return;
        }
        for (const MemberView& member : session->members(variable)) {
            VarRow child;
            child.depth = depth + 1;
            child.key = key + "." + member.name;
            child.text = member.name + " = " + member.value;
            child.value = member.value;
            child.expandable = member.has_children;
            child.expanded = expanded.count(child.key) != 0;
            child.member = member;
            child.has_member = true;
            child.global = global;
            add(std::move(child));
            if (child.expandable && child.expanded) {
                for (const MemberView& nested : session->members(member)) {
                    VarRow leaf;
                    leaf.depth = depth + 2;
                    leaf.key = child.key + "." + nested.name;
                    leaf.text = nested.name + " = " + nested.value;
                    leaf.value = nested.value;
                    leaf.member = nested;
                    leaf.has_member = true;
                    leaf.global = global;
                    add(std::move(leaf));
                }
            }
        }
    };
    for (const VariableView& variable : locals) {
        append(variable, 1, false, "L:");
    }

    add(VarRow{0, row, {}, "", "GLOBALS (" + std::to_string(globals.size()) + ")",
               {}, false, false, true, true, {}, {}, false});
    if (globals.empty()) {
        add(VarRow{1, row, {}, "", "(no globals)", {}, false, false, false, true,
                   {}, {}, false});
    }
    for (const VariableView& variable : globals) {
        append(variable, 1, true, "G:");
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::memory_usage_lines() const {
    std::vector<std::string> lines;
    const std::vector<MemorySpan> spans = session->memory_usage();
    const StackUsage stack = session->stack_usage();
    const bool stack_known = stack.known();
    bool stack_row_seen = false;
    for (const MemorySpan& span : spans) {
        // One row: "<name>  <used>/<reserved>". Both numbers are byte counts in
        // hexadecimal; a used count the target cannot measure is "?" rather
        // than a fabricated zero.
        std::string line = span.name;
        line += "  ";
        line += span.used_known ? hex_size(span.used) : std::string("?");
        line += "/";
        line += hex_size(span.reserved);
        if (span.role == MemoryRole::Stack) {
            // The peak is the one figure the model cannot derive from a live
            // register, so it keeps its own marker: "?" until the machine
            // reports a high-water mark.
            line += " peak ";
            line += stack_known && stack.peak_known ? hex_size(stack.peak)
                                                    : std::string("?");
            stack_row_seen = true;
        }
        lines.push_back(std::move(line));
    }
    if (stack_known && !stack_row_seen) {
        // An adapter that reports the stack but did not include it among its
        // spans still gets the compact stack row.
        std::string line = "stack  ";
        line += hex_size(stack.current);
        line += "/";
        line += hex_size(stack.top - stack.base);
        line += " peak ";
        line += stack.peak_known ? hex_size(stack.peak) : std::string("?");
        lines.push_back(std::move(line));
    }
    if (lines.empty()) {
        lines.emplace_back("(no memory map)");
    }
    return lines;
}

std::vector<std::string> DebuggerSurface::Impl::memory_map_lines() const {
    std::vector<std::string> lines;
    if (!program.loaded) {
        lines.emplace_back("(no target)");
        return lines;
    }
    const std::vector<MemorySpan> spans = session->memory_usage();
    const StackUsage stack = session->stack_usage();
    const bool stack_known = stack.known();
    bool stack_row_seen = false;
    for (const MemorySpan& span : spans) {
        stack_row_seen = stack_row_seen || span.role == MemoryRole::Stack;
    }

    // The name column is padded to the widest span so the address ranges line up
    // as a map. A narrow window clips the right end of a row rather than the
    // numbers: the used/reserved counts come before the range.
    std::size_t name_width = 1;
    for (const MemorySpan& span : spans) {
        name_width = std::max(name_width, span.name.size());
    }
    if (stack_known && !stack_row_seen) {
        // "stack", the synthesized row's name, shares the padded column.
        name_width = std::max(name_width, std::string_view("stack").size());
    }

    const auto append_usage = [&](std::string& line, bool used_known,
                                  std::uint64_t used, std::uint64_t reserved) {
        line += used_known ? hex_size(used) : std::string("?");
        line += "/";
        line += hex_size(reserved);
    };
    const auto append_peak = [&](std::string& line, bool peak_known,
                                 std::uint64_t peak) {
        line += " peak ";
        line += peak_known ? hex_size(peak) : std::string("?");
    };
    const auto append_range = [&](std::string& line, std::uint64_t base,
                                  std::uint64_t reserved) {
        constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
        const std::uint64_t end = reserved > kMax - base ? kMax : base + reserved;
        line += "  ";
        line += hex_size(base);
        line += "-";
        line += hex_size(end);
    };

    for (const MemorySpan& span : spans) {
        std::string line = span.name;
        line.append(name_width - span.name.size(), ' ');
        line += "  ";
        append_usage(line, span.used_known, span.used, span.reserved);
        if (span.role == MemoryRole::Stack) {
            append_peak(line, stack_known && stack.peak_known, stack.peak);
        }
        append_range(line, span.base, span.reserved);
        lines.push_back(std::move(line));
    }
    if (stack_known && !stack_row_seen) {
        // The adapter reports a stack but did not list it among its spans: the
        // MAP view still shows it, with the same unknown-peak marker.
        std::string line = "stack";
        line.append(name_width - std::string_view("stack").size(), ' ');
        line += "  ";
        append_usage(line, true, stack.current, stack.top - stack.base);
        append_peak(line, stack.peak_known, stack.peak);
        append_range(line, stack.base, stack.top - stack.base);
        lines.push_back(std::move(line));
    }
    if (lines.empty()) {
        lines.emplace_back("(no memory map)");
    }
    return lines;
}

std::vector<DebuggerSurface::Impl::StateRow>
DebuggerSurface::Impl::state_rows() const {
    std::vector<StateRow> rows;
    int row = 0;
    int y = layout.state.y + ui::theme::kPanelHeaderHeight + 4;
    const int content_width = layout.state.width - 16;
    const auto push = [&](StateRow::Kind kind, std::string text, Rect rect,
                          bool accent) {
        StateRow state_row;
        state_row.kind = kind;
        state_row.row_index = row;
        state_row.rect = rect;
        state_row.text = std::move(text);
        state_row.accent = accent;
        rows.push_back(std::move(state_row));
    };

    if (!program.loaded) {
        push(StateRow::Kind::Blank, "(no target)",
             Rect{layout.state.x + 8, y, content_width, row_height()}, false);
        return rows;
    }

    const std::vector<ContextInfo> contexts = session->contexts();
    const std::uint32_t selected = session->selected_context();
    for (const ContextInfo& context : contexts) {
        push(StateRow::Kind::Context,
             context.name + "   PC " +
                 hex_value(context.pc, session->layout().address_bits),
             Rect{layout.state.x + 8, y, content_width, row_height()},
             context.id == selected || context.current);
        StateRow& added = rows.back();
        added.context_id = context.id;
        y += row_height();
        ++row;
    }
    push(StateRow::Kind::Blank, "", Rect{layout.state.x + 8, y, content_width, row_height()},
         false);
    y += row_height();
    ++row;

    for (const RegisterGroup& group : session->layout().groups) {
        push(StateRow::Kind::Group, group.title,
             Rect{layout.state.x + 8, y, content_width, row_height()}, false);
        y += row_height();
        ++row;

        if (group.kind == GroupKind::Registers ||
            group.kind == GroupKind::Values) {
            const int columns = std::max(1, group.columns);
            const int cell = std::max(40, content_width / columns);
            for (std::size_t index = 0; index < group.registers.size(); ++index) {
                if (index > 0 && index % static_cast<std::size_t>(columns) == 0) {
                    y += row_height();
                    ++row;
                }
                const RegisterDef& def = group.registers[index];
                ScalarValue value;
                const bool ok = session->read_value(group.id, static_cast<int>(index),
                                                    value);
                std::string text = def.label + "  ";
                text += ok ? register_text(def, value) : "?";
                const int column =
                    static_cast<int>(index) % std::max(1, columns);
                push(StateRow::Kind::Register, std::move(text),
                     Rect{layout.state.x + 8 + column * cell, y, cell, row_height()},
                     def.role == RegisterRole::Pc);
                StateRow& added = rows.back();
                added.group = group.id;
                added.index = static_cast<int>(index);
                added.bits = def.bits;
                added.format = def.format;
                if (index + 1 == group.registers.size()) {
                    y += row_height();
                    ++row;
                }
            }
            if (group.registers.empty()) {
                y += row_height();
                ++row;
            }
        } else if (group.kind == GroupKind::Flags) {
            // One horizontal strip: each flag is a separate clickable cell, and
            // the cells wrap to a new row only when the panel is too narrow.
            std::uint64_t bits = 0;
            session->read_flags(bits);
            const int left = layout.state.x + 8;
            const int available = std::max(1, content_width - 8);
            int cell_x = left;
            bool cell_pending = false;
            for (std::size_t index = 0; index < session->layout().flags.size();
                 ++index) {
                const FlagDef& flag = session->layout().flags[index];
                const bool set = (bits >> flag.bit) & 1U;
                std::string text = flag.label + " " + (set ? "1" : "0");
                const int cell_width =
                    Canvas::text_width(text, FontRole::MonoSmall) + 18;
                if (cell_pending && cell_x - left + cell_width > available) {
                    y += row_height();
                    ++row;
                    cell_x = left;
                    cell_pending = false;
                }
                push(StateRow::Kind::Flag, std::move(text),
                     Rect{cell_x, y, cell_width, row_height()}, set);
                StateRow& added = rows.back();
                added.group = group.id;
                added.index = static_cast<int>(index);
                cell_x += cell_width;
                cell_pending = true;
            }
            if (cell_pending) {
                y += row_height();
                ++row;
            }
        } else if (group.kind == GroupKind::Matrix) {
            for (int matrix_row = 0; matrix_row < group.matrix_rows; ++matrix_row) {
                std::string text = "R" + std::to_string(matrix_row) + "  ";
                char buffer[32] = {};
                for (int column = 0; column < group.matrix_columns; ++column) {
                    float value = 0.0F;
                    if (session->read_matrix(group.id, matrix_row, column, value)) {
                        std::snprintf(buffer, sizeof(buffer), "%g ", value);
                        text += buffer;
                    } else {
                        text += "? ";
                    }
                }
                push(StateRow::Kind::Matrix, std::move(text),
                     Rect{layout.state.x + 8, y, content_width, row_height()}, false);
                StateRow& added = rows.back();
                added.group = group.id;
                added.index = matrix_row;
                y += row_height();
                ++row;
            }
        }
    }

    // MEMORY closes the panel: the same compact rows the headless dump prints,
    // so a scene test asserts the numbers without reading pixels.
    const std::vector<std::string> memory = memory_usage_lines();
    push(StateRow::Kind::Group, "MEMORY",
         Rect{layout.state.x + 8, y, content_width, row_height()}, false);
    y += row_height();
    ++row;
    for (const std::string& line : memory) {
        push(StateRow::Kind::Memory, line,
             Rect{layout.state.x + 8, y, content_width, row_height()}, false);
        y += row_height();
        ++row;
    }
    return rows;
}

std::string DebuggerSurface::Impl::com_title() const {
    if (video_tab) {
        return "VIDEO";
    }
    IComPort* port = session->com_port();
    return port != nullptr ? port->name() : "CONSOLE";
}

std::vector<std::string> DebuggerSurface::Impl::com_display_lines() const {
    std::vector<std::string> lines = com_lines;
    if (!com_current.empty() || lines.empty()) {
        lines.push_back(com_current);
    }
    if (lines.empty()) {
        lines.push_back("(no console output)");
    }
    return lines;
}

std::string DebuggerSurface::Impl::com_status() const {
    IComPort* port = session->com_port();
    if (port == nullptr) {
        return {};
    }
    const ComPortStatus status = port->status();
    std::string text;
    if (status.rx_ready) {
        text += "RX ";
    }
    if (status.tx_ready) {
        text += "TX ";
    }
    if (status.overrun || com_queue_overrun) {
        text += "OVERRUN ";
    }
    if (!com_input.empty()) {
        text += std::to_string(com_input.size()) + " queued";
    }
    return text;
}

void DebuggerSurface::Impl::enqueue_com_input(std::uint8_t byte) {
    if (com_input.size() >= static_cast<std::size_t>(com_input_cap)) {
        com_queue_overrun = true;
        return;
    }
    com_input.push_back(byte);
}

void DebuggerSurface::Impl::poll_com() {
    IComPort* port = session->com_port();
    if (port == nullptr) {
        return;
    }
    for (int count = 0; count < 4096; ++count) {
        std::uint8_t byte = 0;
        if (!port->read_output(byte)) {
            break;
        }
        switch (byte) {
        case '\n':
            com_lines.push_back(com_current);
            com_current.clear();
            break;
        case '\r':
            com_current.clear();
            break;
        case '\b':
            if (!com_current.empty()) {
                com_current.pop_back();
            }
            break;
        case '\f':
            com_lines.clear();
            com_current.clear();
            break;
        case '\t': {
            const std::size_t spaces = 4 - (com_current.size() % 4);
            com_current.append(spaces, ' ');
            break;
        }
        default:
            if (byte >= 32 && byte < 127) {
                com_current.push_back(static_cast<char>(byte));
            }
            break;
        }
    }
    while (!com_input.empty()) {
        if (!port->write_input(com_input.front())) {
            break;
        }
        com_input.pop_front();
    }
    if (static_cast<int>(com_lines.size()) > com_scrollback_limit) {
        com_lines.erase(com_lines.begin(),
                        com_lines.begin() + static_cast<std::ptrdiff_t>(
                                               com_lines.size() -
                                               static_cast<std::size_t>(com_scrollback_limit)));
    }
    update_scroll(SurfacePanel::Com);
    ScrollState& scroll = scroll_state(SurfacePanel::Com);
    if (scroll.autoscroll) {
        scroll.offset = std::max(0, scroll.content - scroll.visible);
    }
}

void DebuggerSurface::Impl::draw_toolbar(Canvas& canvas) {
    const Rect bar = layout.toolbar;
    canvas.fill(bar, ui::theme::kPanel);
    canvas.fill(Rect{bar.x, bar.y + bar.height - 1, bar.width, 1},
                ui::theme::kBorder);
    canvas.text(10, 7, "KRDBG", ui::theme::kAccent, FontRole::UiBold);

    draw_button(canvas, layout.toolbar_run, "RUN",
                running ? kRunGreen : ui::theme::kText,
                running ? kRunGreen : ui::theme::kBorder);
    draw_button(canvas, layout.toolbar_reset, "RESET", ui::theme::kText,
                ui::theme::kBorder);
    draw_button(canvas, layout.toolbar_load, "LOAD", ui::theme::kText,
                ui::theme::kBorder);
    draw_button(canvas, layout.toolbar_build, "BUILD", ui::theme::kText,
                ui::theme::kBorder);
    if (!layout.toolbar_error.empty()) {
        // A retained build failure is still reachable after CLOSE.
        draw_button(canvas, layout.toolbar_error, "ERROR", ui::theme::kBad,
                    ui::theme::kBad);
    }
    if (!layout.toolbar_project.empty()) {
        draw_button(canvas, layout.toolbar_project, "PROJECT", ui::theme::kText,
                    ui::theme::kBorder);
    }
    if (layout.kernel_visible) {
        draw_button(canvas, layout.toolbar_kernel, "KERNEL", ui::theme::kText,
                    ui::theme::kBorder);
    }
    if (layout.step_visible) {
        draw_button(canvas, layout.toolbar_over, "OVER", ui::theme::kText,
                    ui::theme::kBorder);
        draw_button(canvas, layout.toolbar_in, "IN", ui::theme::kText,
                    ui::theme::kBorder);
        draw_button(canvas, layout.toolbar_out, "OUT", ui::theme::kText,
                    ui::theme::kBorder);
        draw_button(canvas, layout.toolbar_breakpoint, "BP", ui::theme::kText,
                    ui::theme::kBorder);
    }
    draw_button(canvas, layout.toolbar_clr, "CLR", ui::theme::kText,
                ui::theme::kBorder);
    if (!layout.toolbar_video.empty()) {
        draw_button(canvas, layout.toolbar_video, "VIDEO",
                    video_tab ? ui::theme::kAccent : ui::theme::kText,
                    video_tab ? ui::theme::kAccent : ui::theme::kBorder);
    }
    for (int row = 0; row < 24; ++row) {
        for (int column = 0; column < 24; ++column) {
            if ((kGearIcon[row] & (1U << (23 - column))) != 0U) {
                canvas.pixel(layout.toolbar_gear.x + column,
                             layout.toolbar_gear.y + row, ui::theme::kDim);
            }
        }
    }

    const ExecutionStats stats = session->stats();
    const std::string stats_text =
        "instr " + std::to_string(stats.instructions) + "   time " +
        format_seconds(stats.run_seconds) + "   ips " +
        format_rate(stats.instructions_per_second());
    const int stats_width = Canvas::text_width(stats_text, FontRole::Ui);
    const int stats_right = layout.toolbar_video.empty()
                                ? layout.toolbar_clr.x - 12
                                : layout.toolbar_video.x - 12;
    canvas.text(std::max(10, stats_right - stats_width), 7, stats_text,
                ui::theme::kStats, FontRole::Ui);
}

void DebuggerSurface::Impl::draw_status_bar(Canvas& canvas) {
    const Rect bar = layout.status;
    canvas.fill(bar, ui::theme::kPanel);
    canvas.fill(Rect{bar.x, bar.y, bar.width, 1}, ui::theme::kBorder);
    const std::string left = status_line();
    canvas.text(10, bar.y + 4, left,
                error_text.empty() ? ui::theme::kDim : ui::theme::kBad,
                FontRole::MonoSmall);
    const std::string right = running ? "F5 PAUSE" : "F5 RUN";
    canvas.text(bar.x + bar.width - Canvas::text_width(right, FontRole::MonoSmall) - 10,
                bar.y + 4, right, ui::theme::kDim, FontRole::MonoSmall);
}

std::string DebuggerSurface::Impl::status_line() const {
    std::string left = "no program loaded";
    if (!error_text.empty()) {
        left = error_text;
    } else if (!load_notice.empty()) {
        // A LOAD/OPEN that switched the machine names the loaded target; the next
        // action clears it.
        left = load_notice;
    } else if (running) {
        left = "running";
    } else if (program.loaded) {
        const std::vector<ContextInfo> contexts = session->contexts();
        const std::uint32_t selected = session->selected_context();
        std::uint64_t pc = program.entry;
        for (const ContextInfo& context : contexts) {
            if (context.id == selected) {
                pc = context.pc;
                break;
            }
        }
        left = "paused at " + hex_value(pc, session->layout().address_bits);
        if (last_stop_known) {
            switch (last_stop_kind) {
            case StopKind::Halted:
                left = "halted";
                if (!last_stop_message.empty()) {
                    left += ": " + last_stop_message;
                }
                break;
            case StopKind::Fault:
                left = "fault";
                if (!last_stop_message.empty()) {
                    left += ": " + last_stop_message;
                }
                break;
            case StopKind::Interrupted:
                left = "paused";
                break;
            case StopKind::Budget:
                left = last_stop_message == "instruction limit"
                           ? "instruction limit reached"
                           : "instruction budget";
                break;
            case StopKind::Retired:
                if (last_stop_message == "breakpoint") {
                    left = "breakpoint at " +
                           hex_value(pc, session->layout().address_bits);
                }
                break;
            }
        }
    }
    return left;
}

bool DebuggerSurface::Impl::chooser_shown() const {
    return interactive && !program.loaded && error_text.empty() && !wizard.open &&
           !editor.open;
}

int DebuggerSurface::Impl::chooser_recent_count() const {
    return std::min<int>(kMaxRecentFiles,
                         static_cast<int>(recent_files.size()));
}

int DebuggerSurface::Impl::chooser_project_count() const {
    return std::min<int>(kMaxChooserProjects,
                         static_cast<int>(chooser_project_rows_cache.size()));
}

int DebuggerSurface::Impl::chooser_hit(int x, int y) const {
    if (layout.chooser_open_project.contains(x, y)) {
        return kChooserHitOpenProject;
    }
    if (layout.chooser_new_project.contains(x, y)) {
        return kChooserHitNewProject;
    }
    if (layout.chooser_open_image.contains(x, y)) {
        return kChooserHitOpenImage;
    }
    if (layout.chooser_open_source.contains(x, y)) {
        return kChooserHitOpenSource;
    }
    if (layout.chooser_quit.contains(x, y)) {
        return kChooserHitQuit;
    }
    for (int index = 0; index < layout.chooser_project_count; ++index) {
        if (layout.chooser_projects[static_cast<std::size_t>(index)].contains(x,
                                                                             y)) {
            return kChooserHitProjectBase + index;
        }
    }
    for (int index = 0; index < layout.chooser_recent_count; ++index) {
        if (layout.chooser_recent[static_cast<std::size_t>(index)].contains(x, y)) {
            return kChooserHitRecentBase + index;
        }
    }
    return kChooserHitNone;
}

void DebuggerSurface::Impl::chooser_mouse(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    const int hit = chooser_hit(event.x, event.y);
    if (hit == kChooserHitQuit) {
        quit_requested = true;
    } else if (hit == kChooserHitOpenProject) {
        chooser_open_project();
    } else if (hit == kChooserHitNewProject) {
        chooser_new_project();
    } else if (hit == kChooserHitOpenImage ||
               hit == kChooserHitOpenSource) {
        chooser_open();
    } else if (hit >= kChooserHitRecentBase) {
        chooser_load_recent(hit - kChooserHitRecentBase);
    } else if (hit >= kChooserHitProjectBase) {
        chooser_open_project_at(hit - kChooserHitProjectBase);
    }
}

bool DebuggerSurface::Impl::chooser_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        return false;
    }
    // Up/Down walk the PROJECTS rows and Enter opens the selected one; with no
    // selection Enter keeps its old meaning and opens an image or source.
    if (event.key == platform::key::Up || event.key == platform::key::Down) {
        const int count = layout.chooser_project_count;
        if (count > 0) {
            if (chooser_project_selected < 0) {
                chooser_project_selected = 0;
            } else if (event.key == platform::key::Down) {
                chooser_project_selected = (chooser_project_selected + 1) % count;
            } else {
                chooser_project_selected = (chooser_project_selected + count - 1) % count;
            }
        }
        return true;
    }
    if (event.key == platform::key::Enter) {
        if (chooser_project_selected >= 0 &&
            chooser_project_selected < layout.chooser_project_count) {
            chooser_open_project_at(chooser_project_selected);
        } else {
            chooser_open();
        }
        return true;
    }
    const int character = event_character(event);
    if (is_letter(character, 'P')) {
        chooser_open_project();
        return true;
    }
    if (is_letter(character, 'N')) {
        chooser_new_project();
        return true;
    }
    if (is_letter(character, 'O')) {
        chooser_open();
        return true;
    }
    if (is_letter(character, 'Q')) {
        return false;
    }
    return true;
}

void DebuggerSurface::Impl::chooser_open() {
    running = false;
    session->pause();
    error_text.clear();
    chooser_message.clear();
    chooser_message_error = false;
    load_notice.clear();
    std::string error;
    const std::string before = host->active_target();
    if (host->choose_and_load(error)) {
        clear_build_error();
        note_load_result(before);
    } else if (project_load_confirm_begin()) {
        // The picked project's external build command needs trust; the card is
        // drawn in front of the chooser and nothing has run.
    } else if (!error.empty()) {
        show_action_error(error, false);
    }
}

void DebuggerSurface::Impl::refresh_chooser_projects() {
    chooser_project_rows_cache.clear();
    const std::vector<std::string>& roots = host->recent_project_roots();
    for (const std::string& root : roots) {
        if (chooser_project_rows_cache.size() >=
            static_cast<std::size_t>(kMaxChooserProjects)) {
            break;
        }
        ProjectRow row;
        row.root = root;
        row.name = project_leaf_name(root);
        const project::LoadResult loaded = project::load_project(root);
        row.available = loaded.ok;
        if (loaded.ok) {
            row.name = project::resolve_name(loaded.project, root);
            std::vector<std::string> targets;
            for (const std::string& id : project::target_ids()) {
                if (loaded.project.targets.find(id) !=
                    loaded.project.targets.end()) {
                    targets.push_back(id);
                }
            }
            row.targets = join_targets(targets);
        }
        chooser_project_rows_cache.push_back(std::move(row));
    }
    if (chooser_project_selected >=
        static_cast<int>(chooser_project_rows_cache.size())) {
        chooser_project_selected = -1;
    }
    projects_dirty = false;
    recompute_layout();
}

std::vector<std::string> DebuggerSurface::Impl::chooser_project_rows() const {
    std::vector<std::string> rows;
    for (const ProjectRow& row : chooser_project_rows_cache) {
        if (!row.available) {
            rows.push_back(row.name + "  unavailable");
        } else if (row.targets.empty()) {
            rows.push_back(row.name);
        } else {
            rows.push_back(row.name + "  " + row.targets);
        }
    }
    return rows;
}

void DebuggerSurface::Impl::chooser_open_project() {
    chooser_message.clear();
    chooser_message_error = false;
    std::string error;
    if (!host->open_project_dialog(error)) {
        if (!error.empty()) {
            chooser_message = error;
            chooser_message_error = true;
        }
        return;
    }
    // The surface does not build or load the project here (Phase 1's project
    // build/CLI path owns that); a successful open updates the history row and
    // opens the project manager so the user lands on the project, not the empty
    // debugger surface.
    chooser_message = "project opened";
    projects_dirty = true;
    refresh_chooser_projects();
    if (project_editor_available()) {
        open_project_editor(0);
    }
}

void DebuggerSurface::Impl::chooser_open_project_at(int index) {
    if (index < 0 || index >= layout.chooser_project_count) {
        return;
    }
    const ProjectRow row =
        chooser_project_rows_cache[static_cast<std::size_t>(index)];
    chooser_message.clear();
    chooser_message_error = false;
    std::string error;
    if (!host->open_project(row.root, error)) {
        chooser_message = error.empty()
                              ? "cannot open \"" + display_folder(row.root) + "\""
                              : error;
        chooser_message_error = true;
        return;
    }
    chooser_message = "opened " + row.name;
    projects_dirty = true;
    refresh_chooser_projects();
    if (project_editor_available()) {
        open_project_editor(0);
    }
}

void DebuggerSurface::Impl::chooser_new_project() {
    chooser_message.clear();
    chooser_message_error = false;
    std::string root;
    std::string error;
    if (!host->choose_new_project_folder(root, error)) {
        if (!error.empty()) {
            chooser_message = error;
            chooser_message_error = true;
        }
        return;
    }
    start_project_wizard(std::move(root));
}

void DebuggerSurface::Impl::chooser_load_recent(int index) {
    if (index < 0 || index >= chooser_recent_count()) {
        return;
    }
    // A successful load reports back through set_program_info, which reorders
    // the recent list; copy the path before the host runs.
    const std::string path = recent_files[static_cast<std::size_t>(index)];
    running = false;
    session->pause();
    error_text.clear();
    chooser_message.clear();
    chooser_message_error = false;
    load_notice.clear();
    const std::string before = host->active_target();
    std::string error;
    if (host->load_path(path, error)) {
        note_load_result(before);
    } else if (!project_load_confirm_begin() && !error.empty()) {
        show_action_error(error, false);
    }
}

void DebuggerSurface::Impl::remember_recent(const std::string& path) {
    const auto found = std::find(recent_files.begin(), recent_files.end(), path);
    if (found != recent_files.end()) {
        recent_files.erase(found);
    }
    recent_files.insert(recent_files.begin(), path);
    if (static_cast<int>(recent_files.size()) > kMaxRecentFiles) {
        recent_files.resize(static_cast<std::size_t>(kMaxRecentFiles));
    }
    layout.chooser_recent_count = chooser_recent_count();
}

void DebuggerSurface::Impl::draw_chooser(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect card = layout.chooser_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kBorder);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);

    const int pad = 36;
    const int left = card.x + pad;
    const int inner = card.width - pad * 2;

    canvas.text(left, card.y + 16, "krdbg", ui::theme::kText, FontRole::UiBold, 3);
    canvas.text(left + 2, card.y + 62, "KR virtual-machine debugger",
                ui::theme::kDim, FontRole::Ui);
    canvas.fill(Rect{left, card.y + 90, inner, 1}, ui::theme::kBorder);

    canvas.text(left, card.y + 100, "START A SESSION", ui::theme::kDim,
                FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.chooser_open_project, "OPEN PROJECT",
                        chooser_hover == kChooserHitOpenProject);
    draw_chooser_button(canvas, layout.chooser_new_project, "NEW PROJECT",
                        chooser_hover == kChooserHitNewProject);
    draw_chooser_button(canvas, layout.chooser_open_image, "OPEN IMAGE",
                        chooser_hover == kChooserHitOpenImage);
    draw_chooser_button(canvas, layout.chooser_open_source, "OPEN SOURCE",
                        chooser_hover == kChooserHitOpenSource);
    draw_chooser_button(canvas, layout.chooser_quit, "QUIT",
                        chooser_hover == kChooserHitQuit);
    canvas.text(left, card.y + 232,
                clip("P project   N new project   O file   Q quit", inner,
                     FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);

    canvas.fill(Rect{left, card.y + 252, inner, 1}, ui::theme::kBorder);
    canvas.text(left, card.y + 260, "PROJECTS", ui::theme::kDim,
                FontRole::MonoSmall);
    if (layout.chooser_project_count == 0) {
        canvas.text(left, layout.chooser_projects[0].y, "(no recent projects)",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else {
        for (int index = 0; index < layout.chooser_project_count; ++index) {
            const Rect row =
                layout.chooser_projects[static_cast<std::size_t>(index)];
            const bool selected = chooser_project_selected == index;
            if (chooser_hover == kChooserHitProjectBase + index || selected) {
                canvas.fill(row, ui::theme::kPanelAlt);
            }
            if (selected) {
                canvas.frame(row, ui::theme::kAccent);
            }
            const ProjectRow& project =
                chooser_project_rows_cache[static_cast<std::size_t>(index)];
            // The row text is drawn as "<name>  <targets>" (or "unavailable");
            // the name and the status column are clipped separately so a long
            // name never pushes the status off the card.
            const std::string status = project.available
                                           ? (project.targets.empty()
                                                  ? std::string()
                                                  : project.targets)
                                           : std::string("unavailable");
            const int status_width =
                status.empty()
                    ? 0
                    : Canvas::text_width(status, FontRole::MonoSmall) + 12;
            canvas.text(row.x + 6, row.y + 3,
                        clip(project.name, row.width - status_width - 12,
                             FontRole::MonoSmall),
                        project.available ? ui::theme::kText : ui::theme::kDim,
                        FontRole::MonoSmall);
            if (!status.empty()) {
                canvas.text(row.x + row.width - status_width + 6, row.y + 3,
                            status,
                            project.available ? ui::theme::kStats
                                              : ui::theme::kBad,
                            FontRole::MonoSmall);
            }
        }
    }

    canvas.fill(Rect{left, layout.chooser_recent_heading.y - 4, inner, 1},
                ui::theme::kBorder);
    canvas.text(left, layout.chooser_recent_heading.y, "RECENT FILES",
                ui::theme::kDim, FontRole::MonoSmall);
    if (recent_files.empty()) {
        canvas.text(left, layout.chooser_recent[0].y + 3,
                    "(no files loaded in this session)", ui::theme::kDim,
                    FontRole::MonoSmall);
    } else {
        for (int index = 0; index < layout.chooser_recent_count; ++index) {
            const Rect row = layout.chooser_recent[static_cast<std::size_t>(index)];
            if (chooser_hover == kChooserHitRecentBase + index) {
                canvas.fill(row, ui::theme::kPanelAlt);
            }
            canvas.text(row.x + 6, row.y + 3,
                        clip(recent_files[static_cast<std::size_t>(index)],
                             row.width - 12, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
        }
    }

    if (!chooser_message.empty()) {
        // Wrap long diagnostics (usually a settings-file path) instead of
        // clipping them at the card edge. Two lines are reserved by the layout;
        // a third is allowed to use the gap above them.
        std::vector<std::string> lines;
        std::string current;
        std::size_t begin = 0;
        while (begin < chooser_message.size() && lines.size() < 3) {
            const std::size_t space = chooser_message.find(' ', begin);
            const std::size_t end =
                space == std::string::npos ? chooser_message.size() : space;
            const std::string word = chooser_message.substr(begin, end - begin);
            const std::string candidate =
                current.empty() ? word : current + " " + word;
            if (!current.empty() &&
                Canvas::text_width(candidate, FontRole::MonoSmall) > inner) {
                lines.push_back(current);
                current = word;
            } else {
                current = candidate;
            }
            if (space == std::string::npos) {
                break;
            }
            begin = space + 1;
        }
        if (!current.empty() && lines.size() < 3) {
            lines.push_back(current);
        }
        const int line_step =
            Canvas::text_height(FontRole::MonoSmall) + 2;
        const int last_y = card.y + card.height - 52;
        const int first_y = last_y - static_cast<int>(lines.size() - 1) * line_step;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            canvas.text(left,
                        first_y + static_cast<int>(index) * line_step,
                        clip(lines[index], inner, FontRole::MonoSmall),
                        chooser_message_error ? ui::theme::kBad
                                              : ui::theme::kStats,
                        FontRole::MonoSmall);
        }
    }
    const std::string footer =
        "--load <path> on the command line also starts a session";
    canvas.text(left, card.y + card.height - 28,
                clip(footer, inner, FontRole::MonoSmall), ui::theme::kDim,
                FontRole::MonoSmall);
}

const char* DebuggerSurface::Impl::wizard_primary_label() const {
    return wizard.page == 2 ? "CREATE" : "NEXT";
}

void DebuggerSurface::Impl::start_project_wizard(std::string root) {
    wizard = ProjectWizardState{};
    wizard.open = true;
    wizard.root = std::move(root);
    wizard.name = project_leaf_name(wizard.root);
    wizard.page = 0;
    wizard.field = 0;
    wizard_rescan_sources();
    refresh_chooser_projects();
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_rescan_sources() {
    wizard.sources.clear();
    for (const std::string& path : scan_project_sources(wizard.root)) {
        ProjectWizardState::SourceRow row;
        row.path = path;
        row.selected = true;
        wizard.sources.push_back(std::move(row));
    }
    wizard.source_cursor = 0;
    wizard.source_scroll = 0;
}

int DebuggerSurface::Impl::wizard_selected_source_count() const {
    return static_cast<int>(
        std::count_if(wizard.sources.begin(), wizard.sources.end(),
                      [](const ProjectWizardState::SourceRow& row) {
                          return row.selected;
                      }));
}

std::vector<std::string> DebuggerSurface::Impl::wizard_source_rows() const {
    std::vector<std::string> rows;
    for (const ProjectWizardState::SourceRow& source : wizard.sources) {
        rows.push_back(std::string(source.selected ? "[x] " : "[ ] ") +
                       source.path);
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::wizard_target_rows() const {
    std::vector<std::string> rows;
    const std::vector<std::string>& ids = project::target_ids();
    for (std::size_t index = 0; index < ids.size() && index < 3; ++index) {
        rows.push_back(std::string(wizard.targets[index] ? "[x] " : "[ ] ") +
                       ids[index]);
    }
    return rows;
}

project::Project DebuggerSurface::Impl::wizard_project_model() const {
    project::Project model;
    model.name = wizard.name;
    model.description = wizard.description;
    model.build_root = std::string(project::kDefaultBuildRoot);
    for (const ProjectWizardState::SourceRow& source : wizard.sources) {
        if (source.selected) {
            model.sources.push_back(source.path);
        }
    }
    const std::vector<std::string>& ids = project::target_ids();
    for (std::size_t index = 0; index < ids.size() && index < 3; ++index) {
        if (wizard.targets[index]) {
            model.targets[ids[index]] =
                project::default_target_profile(ids[index]);
        }
    }
    return model;
}

std::vector<std::string> DebuggerSurface::Impl::wizard_review_lines() const {
    const project::Project model = wizard_project_model();
    const std::string name = project::resolve_name(model, wizard.root);
    std::vector<std::string> rows;
    rows.push_back("name      " + name);
    rows.push_back("folder    " + display_folder(wizard.root));
    rows.push_back("sources   " +
                   std::to_string(wizard_selected_source_count()) +
                   " selected");
    std::vector<std::string> enabled;
    const std::vector<std::string>& ids = project::target_ids();
    for (std::size_t index = 0; index < ids.size() && index < 3; ++index) {
        if (wizard.targets[index]) {
            enabled.push_back(ids[index]);
        }
    }
    rows.push_back("targets   " + join_targets(enabled));
    rows.push_back("project   project.krproj at the folder root");
    for (const std::string& id : enabled) {
        rows.push_back("artifact  " + project::resolve_output(model, id));
    }
    return rows;
}

void DebuggerSurface::Impl::wizard_toggle_source(int index) {
    if (index < 0 || index >= static_cast<int>(wizard.sources.size())) {
        return;
    }
    wizard.sources[static_cast<std::size_t>(index)].selected =
        !wizard.sources[static_cast<std::size_t>(index)].selected;
    wizard.error.clear();
}

void DebuggerSurface::Impl::wizard_toggle_target(int index) {
    if (index < 0 || index >= 3) {
        return;
    }
    wizard.targets[static_cast<std::size_t>(index)] =
        !wizard.targets[static_cast<std::size_t>(index)];
    wizard.error.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_choose_folder() {
    std::string root;
    std::string error;
    if (!host->choose_new_project_folder(root, error)) {
        if (!error.empty()) {
            wizard.error = error;
        }
        return;
    }
    wizard.root = std::move(root);
    wizard.name = project_leaf_name(wizard.root);
    wizard.name_pristine = true;
    wizard.error.clear();
    wizard_rescan_sources();
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_next() {
    wizard.error.clear();
    if (wizard.page == 0) {
        if (wizard.root.empty()) {
            wizard.error = "folder: choose a project folder";
            return;
        }
        wizard.page = 1;
    } else if (wizard.page == 1) {
        wizard.page = 2;
    } else {
        wizard_create_project();
        return;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_back() {
    wizard.error.clear();
    if (wizard.page > 0) {
        --wizard.page;
        recompute_layout();
    }
}

void DebuggerSurface::Impl::wizard_cancel() {
    wizard = ProjectWizardState{};
    chooser_message.clear();
    chooser_message_error = false;
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_create_project() {
    wizard.error.clear();
    // The wizard's own rule first: a project with no source unit is not a
    // project the simple path can build. The project model then validates the
    // document itself (targets, paths, values); save_project_file() adds the
    // root-aware checks and writes atomically, so nothing is written on failure.
    project::Project model = wizard_project_model();
    project::Diagnostics diagnostics = project::validate_project(model, wizard.root);
    if (wizard_selected_source_count() == 0) {
        diagnostics.add_error(
            project::DiagnosticCode::InvalidValue, "sources",
            "select at least one source file for the project");
    }
    // The name is not a stored path, but it names the default artifacts
    // (`<build_root>/<target>/debug/<name>.<target>`), so a separator would turn
    // one image name into an unexpected directory tree.
    if (wizard.name.find('/') != std::string::npos ||
        wizard.name.find('\\') != std::string::npos) {
        diagnostics.add_error(
            project::DiagnosticCode::InvalidValue, "name",
            "the project name must not contain a path separator");
    }
    if (diagnostics.has_errors()) {
        wizard.error = first_project_error_text(diagnostics);
        return;
    }
    const std::string root = wizard.root;
    const std::string file = project::resolve_project_file(root);
    if (!project::save_project_file(file, model, diagnostics)) {
        wizard.error = first_project_error_text(diagnostics);
        if (wizard.error.empty()) {
            wizard.error = "cannot write " + std::string(project::kProjectFileName);
        }
        return;
    }
    const std::string name = project::resolve_name(model, root);

    // The document is written; the wizard is done. Recording the root in the
    // user's recent-project history is the host's step, and a failure there is
    // reported but does not undo the project just created.
    wizard = ProjectWizardState{};
    projects_dirty = true;
    chooser_message = "created " + name + " (" + std::string(project::kProjectFileName) + ")";
    chooser_message_error = false;
    std::string remember_error;
    if (!host->remember_project_root(root, remember_error)) {
        if (!remember_error.empty()) {
            chooser_message = "project created; recent projects: " + remember_error;
            chooser_message_error = true;
        }
    }
    refresh_chooser_projects();
    recompute_layout();
}

bool DebuggerSurface::Impl::wizard_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        wizard_cancel();
        return true;
    }
    // Enter is the primary action on every page; the footer labels it NEXT or
    // CREATE so the keyboard and the button always agree.
    if (event.key == platform::key::Enter) {
        wizard_next();
        return true;
    }
    if (wizard.page == 0) {
        if (event.key == platform::key::Tab) {
            wizard.field = wizard.field == 0 ? 1 : 0;
            return true;
        }
        if (event.key == platform::key::Up || event.key == platform::key::Down) {
            wizard.field = wizard.field == 0 ? 1 : 0;
            return true;
        }
        std::string& text = wizard.field == 0 ? wizard.name : wizard.description;
        if (event.key == platform::key::Backspace) {
            if (!text.empty()) {
                text.pop_back();
            }
            if (wizard.field == 0) {
                wizard.name_pristine = false;
            }
            return true;
        }
        const int character = event_character(event);
        if (character >= 32 && character < 127) {
            if (wizard.field == 0 && wizard.name_pristine) {
                text.clear();
                wizard.name_pristine = false;
            }
            text.push_back(static_cast<char>(character));
        }
        return true;
    }
    if (wizard.page == 1) {
        const int count = static_cast<int>(wizard.sources.size());
        const auto keep_cursor_visible = [&]() {
            if (wizard.source_cursor < wizard.source_scroll) {
                wizard.source_scroll = wizard.source_cursor;
            } else if (layout.wizard_source_count > 0 &&
                       wizard.source_cursor >=
                           wizard.source_scroll + layout.wizard_source_count) {
                wizard.source_scroll =
                    wizard.source_cursor - layout.wizard_source_count + 1;
            }
            recompute_layout();
        };
        if (event.key == platform::key::Up && count > 0) {
            wizard.source_cursor = std::max(0, wizard.source_cursor - 1);
            keep_cursor_visible();
            return true;
        }
        if (event.key == platform::key::Down && count > 0) {
            wizard.source_cursor =
                std::min(count - 1, wizard.source_cursor + 1);
            keep_cursor_visible();
            return true;
        }
        if (event_character(event) == ' ') {
            wizard_toggle_source(wizard.source_cursor);
            return true;
        }
        return true;
    }
    if (event.key == platform::key::Up) {
        wizard.target_cursor = std::max(0, wizard.target_cursor - 1);
        return true;
    }
    if (event.key == platform::key::Down) {
        wizard.target_cursor = std::min(2, wizard.target_cursor + 1);
        return true;
    }
    if (event_character(event) == ' ') {
        wizard_toggle_target(wizard.target_cursor);
        return true;
    }
    return true;
}

void DebuggerSurface::Impl::wizard_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.wizard_cancel.contains(event.x, event.y)) {
        wizard_cancel();
        return;
    }
    if (layout.wizard_next.contains(event.x, event.y)) {
        wizard_next();
        return;
    }
    if (wizard.page > 0 &&
        layout.wizard_back.contains(event.x, event.y)) {
        wizard_back();
        return;
    }
    if (wizard.page == 0) {
        if (layout.wizard_choose_folder.contains(event.x, event.y)) {
            wizard_choose_folder();
            return;
        }
        if (layout.wizard_name.contains(event.x, event.y)) {
            wizard.field = 0;
            return;
        }
        if (layout.wizard_description.contains(event.x, event.y)) {
            wizard.field = 1;
            return;
        }
        return;
    }
    if (wizard.page == 1) {
        for (int index = 0; index < layout.wizard_source_count; ++index) {
            const int source_index = wizard.source_scroll + index;
            if (source_index >= static_cast<int>(wizard.sources.size())) {
                break;
            }
            if (layout.wizard_source_rows[static_cast<std::size_t>(index)]
                    .contains(event.x, event.y)) {
                wizard.source_cursor = source_index;
                wizard_toggle_source(source_index);
                return;
            }
        }
        return;
    }
    for (int index = 0; index < 3; ++index) {
        if (layout.wizard_target_checks[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            wizard.target_cursor = index;
            wizard_toggle_target(index);
            return;
        }
    }
}

void DebuggerSurface::Impl::draw_project_wizard(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect card = layout.wizard_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kBorder);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);

    const int left = card.x + 28;
    const int inner = card.width - 56;
    canvas.text(left, card.y + 16, "NEW PROJECT", ui::theme::kText,
                FontRole::UiBold, 2);
    std::string page_label;
    switch (wizard.page) {
    case 0: page_label = "1/3  PROJECT"; break;
    case 1: page_label = "2/3  SOURCES"; break;
    default: page_label = "3/3  TARGETS"; break;
    }
    canvas.text(card.x + card.width - 28 -
                    Canvas::text_width(page_label, FontRole::MonoSmall),
                card.y + 22, page_label, ui::theme::kDim, FontRole::MonoSmall);
    canvas.fill(Rect{left, card.y + 52, inner, 1}, ui::theme::kBorder);

    if (wizard.page == 0) {
        canvas.text(left, card.y + 64, "FOLDER", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(left, card.y + 82,
                    clip(display_folder(wizard.root), inner - 160,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        draw_chooser_button(canvas, layout.wizard_choose_folder,
                            "CHOOSE FOLDER", false);

        canvas.text(left, card.y + 122, "NAME", ui::theme::kDim,
                    FontRole::MonoSmall);
        const bool name_focused = wizard.field == 0;
        canvas.fill(layout.wizard_name,
                    name_focused ? ui::theme::kPanelAlt : ui::theme::kPanel);
        canvas.frame(layout.wizard_name,
                     name_focused ? ui::theme::kAccent : ui::theme::kBorder);
        canvas.text(layout.wizard_name.x + 6, layout.wizard_name.y + 4,
                    clip(wizard.name, layout.wizard_name.width - 12,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);

        canvas.text(left, card.y + 170, "DESCRIPTION", ui::theme::kDim,
                    FontRole::MonoSmall);
        const bool description_focused = wizard.field == 1;
        canvas.fill(layout.wizard_description,
                    description_focused ? ui::theme::kPanelAlt
                                        : ui::theme::kPanel);
        canvas.frame(layout.wizard_description,
                     description_focused ? ui::theme::kAccent
                                         : ui::theme::kBorder);
        canvas.text(layout.wizard_description.x + 6,
                    layout.wizard_description.y + 4,
                    clip(wizard.description,
                         layout.wizard_description.width - 12,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);

        canvas.text(left, card.y + 228, "BUILD ROOT", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(left, card.y + 246,
                    host_path(project::kDefaultBuildRoot), ui::theme::kText,
                    FontRole::MonoSmall);
        canvas.text(left, card.y + 264,
                    "build artifacts stay under the project folder",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else if (wizard.page == 1) {
        const std::string count =
            std::to_string(wizard_selected_source_count()) + " / " +
            std::to_string(wizard.sources.size()) + " selected";
        canvas.text(left, card.y + 64, "SOURCES", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(card.x + card.width - 28 -
                        Canvas::text_width(count, FontRole::MonoSmall),
                    card.y + 64, count, ui::theme::kStats,
                    FontRole::MonoSmall);
        canvas.text(left, card.y + 82,
                    clip("EVERY .c .cc .cpp .cxx .s FILE UNDER " +
                             display_folder(wizard.root),
                         inner, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
        const std::vector<std::string> rows = wizard_source_rows();
        if (layout.wizard_source_count == 0) {
            canvas.text(left, card.y + 100,
                        "(no supported source files found in this folder)",
                        ui::theme::kDim, FontRole::MonoSmall);
        } else {
            for (int index = 0; index < layout.wizard_source_count; ++index) {
                const int source_index = wizard.source_scroll + index;
                if (source_index >= static_cast<int>(wizard.sources.size())) {
                    break;
                }
                const Rect row =
                    layout.wizard_source_rows[static_cast<std::size_t>(index)];
                const bool current = wizard.source_cursor == source_index;
                if (current) {
                    canvas.frame(row, ui::theme::kAccent);
                }
                canvas.text(row.x + 6, row.y + 3,
                            clip(rows[static_cast<std::size_t>(source_index)],
                                 row.width - 12, FontRole::MonoSmall),
                            wizard.sources[static_cast<std::size_t>(source_index)]
                                    .selected
                                ? ui::theme::kText
                                : ui::theme::kDim,
                            FontRole::MonoSmall);
            }
        }
        // The page hint sits one line above the footer's keyboard hint; the two
        // are separate rows so they never overdraw.
        canvas.text(left, layout.wizard_next.y - 46,
                    "click a file, or Space, to include or exclude it",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else {
        canvas.text(left, card.y + 64, "TARGETS", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(left, card.y + 82,
                    "all three machines are enabled by default",
                    ui::theme::kDim, FontRole::MonoSmall);
        const std::vector<std::string> rows = wizard_target_rows();
        for (std::size_t index = 0;
             index < rows.size() &&
             index < layout.wizard_target_checks.size();
             ++index) {
            const Rect row =
                layout.wizard_target_checks[index];
            if (wizard.target_cursor == static_cast<int>(index)) {
                canvas.frame(row, ui::theme::kAccent);
            }
            canvas.text(row.x + 6, row.y + 4,
                        clip(rows[index], row.width - 12, FontRole::MonoSmall),
                        wizard.targets[index] ? ui::theme::kText
                                             : ui::theme::kDim,
                        FontRole::MonoSmall);
        }
        canvas.fill(Rect{left, card.y + 196, inner, 1}, ui::theme::kBorder);
        canvas.text(left, card.y + 204, "REVIEW", ui::theme::kDim,
                    FontRole::MonoSmall);
        const std::vector<std::string> review = wizard_review_lines();
        int y = card.y + 224;
        for (const std::string& line : review) {
            canvas.text(left, y, clip(line, inner, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
            y += 16;
            if (y > layout.wizard_next.y - 24) {
                break;
            }
        }
    }

    // The banner sits above the footer so the field that failed never moves; the
    // footer's primary label already names the action that failed.
    if (!wizard.error.empty()) {
        canvas.text(left, layout.wizard_next.y - 26,
                    clip("error: " + wizard.error, inner,
                         FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    } else {
        canvas.text(left, layout.wizard_next.y - 26,
                    "Enter: " + std::string(wizard_primary_label()) +
                        ".  Esc: cancel.",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.wizard_cancel, "CANCEL", false);
    draw_chooser_button(canvas, layout.wizard_next, wizard_primary_label(),
                        false);
    if (wizard.page > 0) {
        draw_chooser_button(canvas, layout.wizard_back, "BACK", false);
    }
}

// ---------------------------------------------------------------------------
// Project manager editor (docs/project-manager-plan.md §5.3, Phase 3)
// ---------------------------------------------------------------------------

bool DebuggerSurface::Impl::project_editor_available() const {
    return host->open_project() != nullptr;
}

bool DebuggerSurface::Impl::project_editor_dirty() const {
    return !(editor.draft == editor.saved);
}

void DebuggerSurface::Impl::open_project_editor(int tab) {
    const project::Project* open = host->open_project();
    if (open == nullptr) {
        return;
    }
    if (editor.open) {
        retain_project_editor_state();
    }
    // A project session supersedes single-source build diagnostics; the popup
    // would otherwise stay retained behind a modal that owns the input.
    clear_build_error();
    editor = ProjectEditorState{};
    editor.open = true;
    editor.tab = std::clamp(tab, 0, 4);
    editor.draft = *open;
    editor.saved = *open;
    editor.location = host->open_project_location();
    quit_after_editor_close = false;
    // The last build's rows/log and the target selection are keyed by the
    // project identity: reopening the same project restores them (so a failed
    // build stays inspectable after DEBUG/CANCEL), a different project starts
    // clean rather than showing another document's log.
    restore_project_editor_state();
    // The program on screen fixed a machine (a LOAD/OPEN or a build auto-load),
    // so the target selection follows it: the editor never presents a different
    // target as the one being debugged. With no image loaded the session's last
    // selection for this project is kept instead of snapping to the first target.
    const std::string active = host->active_target();
    if (!active.empty()) {
        project_editor_select_target(active);
    } else if (retained_editor.valid && !retained_editor.target.empty()) {
        project_editor_select_target(retained_editor.target);
    }
    if (!editor_target_id().empty()) {
        retained_editor.target = editor_target_id();
    }
    // The editor is the active modal, so a stale wizard cannot draw behind it.
    wizard = ProjectWizardState{};
    project_editor_validate();
    project_editor_refresh_external();
    recompute_layout();
}

void DebuggerSurface::Impl::retain_project_editor_state() {
    if (!editor.open) {
        return;
    }
    retained_editor.valid = true;
    retained_editor.root = editor.location.root;
    retained_editor.file = editor.location.file;
    retained_editor.target = editor_target_id();
    retained_editor.build_results = editor.build_results;
    retained_editor.last_good_images = editor.last_good_images;
    retained_editor.build_error = editor.build_error;
    retained_editor.build_status = editor.build_status;
    retained_editor.build_log = editor.build_log;
    retained_editor.build_log_scroll = editor.build_log_scroll;
}

void DebuggerSurface::Impl::restore_project_editor_state() {
    const bool matches = retained_editor.valid &&
                         retained_editor.root == editor.location.root &&
                         retained_editor.file == editor.location.file;
    if (!matches) {
        retained_editor = ProjectEditorRetained{};
        return;
    }
    editor.build_results = retained_editor.build_results;
    editor.last_good_images = retained_editor.last_good_images;
    editor.build_error = retained_editor.build_error;
    editor.build_status = retained_editor.build_status;
    editor.build_log = retained_editor.build_log;
    editor.build_log_scroll = retained_editor.build_log_scroll;
    // The wrapped log stays closed on reopen: the Build tab's retained rows and
    // LOG button make the complete text one click away without a modal popping
    // up over the restored editor.
    editor.build_log_open = false;
}

void DebuggerSurface::Impl::close_project_editor() {
    retain_project_editor_state();
    editor = ProjectEditorState{};
    quit_after_editor_close = false;
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_request_close() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (project_editor_dirty()) {
        editor.confirm = true;
        editor.confirm_focus = 0;
        recompute_layout();
        return;
    }
    close_project_editor();
}

bool DebuggerSurface::Impl::project_editor_request_quit() {
    if (!editor.open) {
        return false;
    }
    // The window close is a close request like any other: a dirty draft gets the
    // same SAVE / DISCARD / CANCEL card the DEBUG, CANCEL and Escape exits use,
    // and a dirty-less draft returns to the debugger and lets the window close.
    // A pending decision or read-only overlay is drawn above that card, so drop
    // it first (nothing has run for a pending external build).
    if (editor.build_log_open) {
        editor.build_log_open = false;
    }
    if (editor.external_confirm) {
        editor.external_confirm = false;
        editor.build_status = "external: cancelled; nothing ran";
    }
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (project_editor_dirty()) {
        quit_after_editor_close = true;
        editor.confirm = true;
        editor.confirm_focus = 0;
        recompute_layout();
        return true;
    }
    close_project_editor();
    return false;
}

std::string DebuggerSurface::Impl::editor_target_id() const {
    const std::vector<std::string> ids = enabled_target_ids(editor.draft);
    if (ids.empty()) {
        return {};
    }
    const int index =
        std::clamp(editor.target_cursor, 0, static_cast<int>(ids.size()) - 1);
    return ids[static_cast<std::size_t>(index)];
}

const project::TargetProfile* DebuggerSurface::Impl::editor_profile() const {
    const std::string id = editor_target_id();
    if (id.empty()) {
        return nullptr;
    }
    const auto found = editor.draft.targets.find(id);
    return found == editor.draft.targets.end() ? nullptr : &found->second;
}

project::TargetProfile* DebuggerSurface::Impl::editor_profile() {
    const std::string id = editor_target_id();
    if (id.empty()) {
        return nullptr;
    }
    const auto found = editor.draft.targets.find(id);
    return found == editor.draft.targets.end() ? nullptr : &found->second;
}

std::string DebuggerSurface::Impl::editor_field_value(int tab, int field) const {
    if (tab == 0) {
        switch (field) {
        case 0: return editor.draft.name;
        case 1: return editor.draft.description;
        case 2: return editor.draft.build_root;
        default: return {};
        }
    }
    if (tab == 2) {
        const project::TargetProfile* profile = editor_profile();
        if (profile == nullptr) {
            return {};
        }
        switch (static_cast<TargetField>(field)) {
        case TargetField::Output: return profile->output;
        case TargetField::Optimization: return profile->optimization;
        case TargetField::Entry: return profile->entry;
        case TargetField::Base: return profile->base;
        case TargetField::FarCalls: return profile->far_calls ? "on" : "off";
        case TargetField::Includes:
            return join_list_field(profile->include_paths);
        case TargetField::Defines: return join_list_field(profile->defines);
        }
        return {};
    }
    if (tab == 3) {
        const project::TargetProfile* profile = editor_profile();
        if (profile == nullptr) {
            return {};
        }
        switch (static_cast<LibraryRow>(field)) {
        case LibraryRow::RuntimeUnits:
            return join_list_field(profile->runtime_units);
        case LibraryRow::LibraryObjects:
            return join_list_field(profile->library_objects);
        default:
            return {};
        }
    }
    return {};
}

void DebuggerSurface::Impl::editor_set_field(int tab, int field,
                                             const std::string& value) {
    if (tab == 0) {
        switch (field) {
        case 0: editor.draft.name = value; break;
        case 1: editor.draft.description = value; break;
        case 2: editor.draft.build_root = value; break;
        default: break;
        }
        return;
    }
    if (tab == 2) {
        project::TargetProfile* profile = editor_profile();
        if (profile == nullptr) {
            return;
        }
        switch (static_cast<TargetField>(field)) {
        case TargetField::Output: profile->output = value; break;
        case TargetField::Optimization: profile->optimization = value; break;
        case TargetField::Entry: profile->entry = value; break;
        case TargetField::Base: profile->base = value; break;
        case TargetField::FarCalls:
            profile->far_calls =
                value == "on" || value == "true" || value == "1";
            break;
        case TargetField::Includes:
            profile->include_paths = split_list_field(value);
            break;
        case TargetField::Defines: profile->defines = split_list_field(value); break;
        }
        return;
    }
    if (tab == 3) {
        project::TargetProfile* profile = editor_profile();
        if (profile == nullptr) {
            return;
        }
        switch (static_cast<LibraryRow>(field)) {
        case LibraryRow::RuntimeUnits:
            profile->runtime_units = split_list_field(value);
            break;
        case LibraryRow::LibraryObjects:
            profile->library_objects = split_list_field(value);
            break;
        default:
            break;
        }
    }
}

bool DebuggerSurface::Impl::project_editor_validate() {
    editor.diagnostics =
        validate_editor_draft(editor.draft, editor.location.root);
    if (editor.diagnostics.has_errors()) {
        editor.error = first_project_error_text(editor.diagnostics);
        return false;
    }
    editor.error.clear();
    return true;
}

void DebuggerSurface::Impl::project_editor_begin_edit(int field) {
    editor.editing = true;
    editor.edit_field = field;
    editor.edit_buffer = editor_field_value(editor.tab, field);
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_commit_edit() {
    if (!editor.editing) {
        return;
    }
    const int tab = editor.tab;
    const int field = editor.edit_field;
    const std::string value = editor.edit_buffer;
    editor.editing = false;
    editor.edit_field = -1;
    editor.edit_buffer.clear();
    editor_set_field(tab, field, value);
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_cancel_edit() {
    editor.editing = false;
    editor.edit_field = -1;
    editor.edit_buffer.clear();
    recompute_layout();
}

std::vector<std::string> DebuggerSurface::Impl::editor_source_rows() const {
    return editor.draft.sources;
}

std::vector<std::string> DebuggerSurface::Impl::editor_target_rows() const {
    std::vector<std::string> rows;
    for (const std::string& id : project::target_ids()) {
        rows.push_back(std::string(editor.draft.targets.find(id) !=
                                           editor.draft.targets.end()
                                       ? "[x] "
                                       : "[ ] ") +
                       id);
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::editor_override_rows() const {
    const std::string id = editor_target_id();
    if (id.empty()) {
        return {"(no enabled target)"};
    }
    const project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return {"(no enabled target)"};
    }
    const auto field_row = [&](const char* label, TargetField field) {
        const bool active =
            editor.editing && editor.edit_field == static_cast<int>(field);
        std::string value = active
                                ? editor.edit_buffer + "_"
                                : editor_field_value(2, static_cast<int>(field));
        if (field == TargetField::Entry || field == TargetField::Base) {
            if (value.empty()) {
                value = "(toolchain default)";
            }
        } else if (field == TargetField::Output) {
            if (value.empty()) {
                value = "(default) " + project::resolve_output(editor.draft, id);
            }
        } else if (field == TargetField::Includes ||
                   field == TargetField::Defines) {
            if (value.empty()) {
                value = "(none)";
            }
        }
        return std::string(label) + ": " + value;
    };
    std::vector<std::string> rows;
    rows.push_back(field_row("output", TargetField::Output));
    rows.push_back(field_row("optimization", TargetField::Optimization));
    rows.push_back(field_row("entry", TargetField::Entry));
    rows.push_back(field_row("base", TargetField::Base));
    rows.push_back(field_row("far_calls", TargetField::FarCalls));
    rows.push_back(field_row("includes", TargetField::Includes));
    rows.push_back(field_row("defines", TargetField::Defines));
    return rows;
}

// The LIBRARIES tab (Phase 4A): one target at a time, its runtime/libraries
// automatic-or-manual mode, and the manual object lists in link order. The row
// order is the enum order because the click/key code indexes rows by LibraryRow.
std::vector<std::string> DebuggerSurface::Impl::editor_library_rows() const {
    const std::string id = editor_target_id();
    if (id.empty()) {
        return {"(no enabled target; enable one on the Targets tab)"};
    }
    const project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return {"(no enabled target; enable one on the Targets tab)"};
    }
    const bool runtime_auto = profile->runtime == project::AutoMode::Auto;
    const bool libraries_auto = profile->libraries == project::AutoMode::Auto;
    // A list row shows the edit buffer with a cursor while it is being typed.
    const auto list_value = [&](LibraryRow row, const std::vector<std::string>& list,
                                std::string_view automatic_text) {
        const bool active =
            editor.editing && editor.edit_field == static_cast<int>(row);
        if (active) {
            return editor.edit_buffer + "_";
        }
        if ((row == LibraryRow::RuntimeUnits && runtime_auto) ||
            (row == LibraryRow::LibraryObjects && libraries_auto)) {
            return std::string(automatic_text);
        }
        return list.empty() ? std::string("(none)") : join_list_field(list);
    };
    const auto mode_text = [](bool automatic) {
        return automatic ? std::string("automatic (standard)")
                         : std::string("manual");
    };
    return {
        "target: " + id + "   (click to switch target)",
        "runtime: " + mode_text(runtime_auto) + "   (click to toggle)",
        "runtime units (link order): " +
            list_value(LibraryRow::RuntimeUnits, profile->runtime_units,
                       "(automatic)"),
        "libraries: " + mode_text(libraries_auto) + "   (click to toggle)",
        "library objects (link order): " +
            list_value(LibraryRow::LibraryObjects, profile->library_objects,
                       "(automatic)"),
        "link order: runtime, then project units, then libraries",
    };
}

void DebuggerSurface::Impl::project_editor_toggle_library_mode(int row) {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    if (row == static_cast<int>(LibraryRow::RuntimeMode)) {
        if (profile->runtime == project::AutoMode::Auto) {
            profile->runtime = project::AutoMode::Manual;
        } else {
            // The model rejects objects listed while the mode is automatic, so
            // returning to automatic discards the manual list it replaced.
            profile->runtime = project::AutoMode::Auto;
            profile->runtime_units.clear();
        }
    } else if (row == static_cast<int>(LibraryRow::LibrariesMode)) {
        if (profile->libraries == project::AutoMode::Auto) {
            profile->libraries = project::AutoMode::Manual;
        } else {
            profile->libraries = project::AutoMode::Auto;
            profile->library_objects.clear();
        }
    }
    // The Libraries tab's row cursor follows the mode row it toggled, so a
    // repeated Enter toggles the same setting instead of editing a list.
    editor.library_row = row;
    project_editor_validate();
    recompute_layout();
}

// The Libraries tab's target row cycles the enabled targets: one target's
// profile is edited at a time, exactly like the Targets tab's override rows.
void DebuggerSurface::Impl::project_editor_next_library_target() {
    const std::vector<std::string> ids = enabled_target_ids(editor.draft);
    if (ids.empty()) {
        return;
    }
    editor.target_cursor =
        (std::clamp(editor.target_cursor, 0, static_cast<int>(ids.size()) - 1) +
         1) %
        static_cast<int>(ids.size());
    // The Targets tab's source-override selection refers to the profile that was
    // selected before this switch, so start it over rather than reinterpreting
    // the index against a different target.
    editor.target_source_selected = -1;
    editor.target_source_scroll = 0;
    recompute_layout();
}

std::vector<std::string> DebuggerSurface::Impl::editor_build_rows() const {
    std::vector<std::string> rows;
    for (const ProjectBuildStatus& status : editor.build_results) {
        if (status.clean) {
            rows.push_back(status.target + ": clean" +
                           (status.ok ? "" : " failed: " + status.error));
            continue;
        }
        if (status.ok) {
            rows.push_back(status.target + ": built " + status.image);
            continue;
        }
        std::string preserved = status.preserved_image;
        if (preserved.empty()) {
            const auto found = editor.last_good_images.find(status.target);
            if (found != editor.last_good_images.end()) {
                preserved = found->second;
            }
        }
        std::string row = status.target + ": failed: " +
                          (status.error.empty() ? "build failed" : status.error);
        if (!preserved.empty()) {
            row += " (kept last good image " + preserved + ")";
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::editor_rows() const {
    switch (editor.tab) {
    case 0: {
        const auto general_row = [&](const char* label, int field) {
            const bool active = editor.editing && editor.edit_field == field;
            return std::string(label) + ": " +
                   (active ? editor.edit_buffer + "_"
                           : editor_field_value(0, field));
        };
        return {general_row("name", 0), general_row("description", 1),
                general_row("build root", 2)};
    }
    case 1:
        return editor_source_rows();
    case 2: {
        std::vector<std::string> rows = editor_target_rows();
        const std::vector<std::string> overrides = editor_override_rows();
        rows.insert(rows.end(), overrides.begin(), overrides.end());
        // The source-override section follows the profile rows for the selected
        // target. It exists for every enabled target, even when both lists are
        // empty, so the draw path can always label it; the rows themselves are
        // the additions, exclusions and effective set in draw order.
        if (editor_profile() != nullptr) {
            const std::vector<std::string> sources =
                editor_target_source_rows();
            rows.insert(rows.end(), sources.begin(), sources.end());
        }
        return rows;
    }
    case 3:
        return editor_library_rows();
    default:
        return editor_build_rows();
    }
}

void DebuggerSurface::Impl::project_editor_toggle_target(int index) {
    const std::vector<std::string>& ids = project::target_ids();
    if (index < 0 || index >= static_cast<int>(ids.size())) {
        return;
    }
    const std::string& id = ids[static_cast<std::size_t>(index)];
    if (editor.draft.targets.find(id) != editor.draft.targets.end()) {
        editor.draft.targets.erase(id);
    } else {
        editor.draft.targets[id] = project::default_target_profile(id);
    }
    const std::vector<std::string> enabled = enabled_target_ids(editor.draft);
    editor.target_cursor =
        enabled.empty()
            ? 0
            : std::clamp(editor.target_cursor, 0,
                         static_cast<int>(enabled.size()) - 1);
    if (editor.target_row >= 3 &&
        static_cast<std::size_t>(editor.target_row - 3) >=
            static_cast<std::size_t>(TargetField::Defines) + 1) {
        editor.target_row = 0;
    }
    // Enabling/disabling a target changes which profile the source-override
    // section edits, so its selection starts over.
    editor.target_source_selected = -1;
    editor.target_source_scroll = 0;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_add_sources() {
    std::string file;
    std::string error;
    if (!host->choose_source_file_dialog(file, error)) {
        if (!error.empty()) {
            editor.error = error;
        }
        return;
    }
    const std::string relative = relative_to_root(editor.location.root, file);
    if (relative.empty()) {
        editor.error = "\"" + host_path(file) +
                       "\" is outside the project root; external sources need "
                       "an explicit external entry";
        return;
    }
    if (std::find(editor.draft.sources.begin(), editor.draft.sources.end(),
                  relative) != editor.draft.sources.end()) {
        editor.error = "sources: \"" + relative + "\" is already listed";
        return;
    }
    editor.draft.sources.push_back(relative);
    editor.source_selected = static_cast<int>(editor.draft.sources.size()) - 1;
    editor.source_cursor = editor.source_selected;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_add_folder() {
    std::string folder;
    std::string error;
    if (!host->choose_folder_dialog(folder, error)) {
        if (!error.empty()) {
            editor.error = error;
        }
        return;
    }
    int added = 0;
    int outside = 0;
    for (const std::string& unit : scan_project_sources(folder)) {
        const std::string absolute =
            project::resolve_relative_path(folder, unit);
        const std::string relative =
            relative_to_root(editor.location.root, absolute);
        if (relative.empty()) {
            ++outside;
            continue;
        }
        if (std::find(editor.draft.sources.begin(), editor.draft.sources.end(),
                      relative) != editor.draft.sources.end()) {
            continue;
        }
        editor.draft.sources.push_back(relative);
        ++added;
    }
    if (added == 0) {
        editor.error = outside > 0
                           ? "the selected folder is outside the project root; "
                             "external sources need an explicit external entry"
                           : "the selected folder holds no new supported sources";
        return;
    }
    editor.source_selected = static_cast<int>(editor.draft.sources.size()) - 1;
    editor.source_cursor = editor.source_selected;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_remove_source() {
    int index = editor.source_selected >= 0 ? editor.source_selected
                                            : editor.source_cursor;
    if (index < 0 ||
        index >= static_cast<int>(editor.draft.sources.size())) {
        return;
    }
    editor.draft.sources.erase(editor.draft.sources.begin() + index);
    editor.source_selected = -1;
    editor.source_cursor =
        editor.draft.sources.empty()
            ? 0
            : std::min(index,
                       static_cast<int>(editor.draft.sources.size()) - 1);
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_move_source(int delta) {
    int index = editor.source_selected >= 0 ? editor.source_selected
                                            : editor.source_cursor;
    const int count = static_cast<int>(editor.draft.sources.size());
    if (index < 0 || index >= count) {
        return;
    }
    const int destination = index + delta;
    if (destination < 0 || destination >= count) {
        return;
    }
    std::swap(editor.draft.sources[static_cast<std::size_t>(index)],
              editor.draft.sources[static_cast<std::size_t>(destination)]);
    editor.source_selected = destination;
    editor.source_cursor = destination;
    recompute_layout();
}

// --- TARGETS tab: per-target source overrides ------------------------------
//
// This section edits the selected target's `TargetProfile::sources` only. The
// shared list stays the SOURCES tab's job: an addition that duplicates a shared
// unit is a model `Conflict`, so it is refused here with a diagnostic instead of
// silently changing the shared list. The rows show the effective set the build
// engine derives, including markers for a conflict another tab produced (a
// global source added after a target addition) and for stale exclusions the
// model accepts but the build ignores.

std::vector<TargetSourceRow>
DebuggerSurface::Impl::editor_target_source_entries() const {
    if (editor_target_id().empty()) {
        return {};
    }
    const project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return {};
    }
    return target_source_rows(editor.draft, *profile);
}

int DebuggerSurface::Impl::target_source_max_rows() const {
    // The TARGETS tab's fixed bands, mirroring recompute_layout: three target
    // check rows, seven override rows, then the source-override strip and its
    // rows at a fixed origin. The last source row must clear the footer hint
    // line drawn 24 px above the footer.
    const int editor_height = std::min(720, height - 40);
    const int panel_y = (height - editor_height) / 2;
    const int first_row_y = panel_y + 422;
    const int limit_y = panel_y + editor_height - 68;
    // A row is 22 px apart and 20 px tall.
    const int available = limit_y - first_row_y - 20;
    if (available < 0) {
        return 0;
    }
    return available / 22 + 1;
}

int DebuggerSurface::Impl::target_source_visible_rows() const {
    return std::min(static_cast<int>(editor_target_source_entries().size()),
                    target_source_max_rows());
}

void DebuggerSurface::Impl::clamp_target_source_state() {
    const int count = static_cast<int>(editor_target_source_entries().size());
    const int visible = std::min(count, target_source_max_rows());
    if (count == 0) {
        editor.target_source_selected = -1;
        editor.target_source_scroll = 0;
        return;
    }
    editor.target_source_selected =
        std::clamp(editor.target_source_selected, -1, count - 1);
    int scroll = std::max(0, editor.target_source_scroll);
    if (editor.target_source_selected >= 0) {
        if (editor.target_source_selected < scroll) {
            scroll = editor.target_source_selected;
        }
        if (visible > 0 && editor.target_source_selected >= scroll + visible) {
            scroll = editor.target_source_selected - visible + 1;
        }
    }
    editor.target_source_scroll =
        std::clamp(scroll, 0, std::max(0, count - visible));
}

std::vector<std::string>
DebuggerSurface::Impl::editor_target_source_rows() const {
    const std::vector<TargetSourceRow> entries = editor_target_source_entries();
    const int count = static_cast<int>(entries.size());
    const int visible = std::min(count, target_source_max_rows());
    if (visible <= 0) {
        return {};
    }
    const int first =
        std::clamp(editor.target_source_scroll, 0, std::max(0, count - visible));
    std::vector<std::string> rows;
    for (int index = first; index < std::min(count, first + visible); ++index) {
        rows.push_back(
            target_source_row_text(entries[static_cast<std::size_t>(index)]));
    }
    return rows;
}

void DebuggerSurface::Impl::project_editor_target_add_sources() {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::string id = editor_target_id();
    std::string file;
    std::string error;
    if (!host->choose_source_file_dialog(file, error)) {
        if (!error.empty()) {
            editor.error = error;
        }
        return;
    }
    const std::string relative = relative_to_root(editor.location.root, file);
    if (relative.empty()) {
        editor.error = "\"" + host_path(file) +
                       "\" is outside the project root; external sources need "
                       "an explicit external entry";
        return;
    }
    const std::string normalized = project::normalize_relative_path(relative);
    if (list_contains_normalized(profile->sources.exclude, normalized)) {
        editor.error = "target sources: \"" + relative + "\" is excluded for " +
                       id + "; select the exclusion row and use INCLUDE";
        return;
    }
    if (list_contains_normalized(editor.draft.sources, normalized)) {
        editor.error = "target sources: \"" + relative +
                       "\" is already a shared source; remove it from the "
                       "SOURCES tab first";
        return;
    }
    if (list_contains_normalized(profile->sources.add, normalized)) {
        editor.error =
            "target sources: \"" + relative + "\" is already added for " + id;
        return;
    }
    profile->sources.add.push_back(relative);
    int additions = 0;
    for (const std::string& entry : profile->sources.add) {
        if (!project::normalize_relative_path(entry).empty()) {
            ++additions;
        }
    }
    editor.target_source_selected = additions - 1;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_target_add_folder() {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::string id = editor_target_id();
    std::string folder;
    std::string error;
    if (!host->choose_folder_dialog(folder, error)) {
        if (!error.empty()) {
            editor.error = error;
        }
        return;
    }
    int added = 0;
    int outside = 0;
    int known = 0;
    int excluded = 0;
    for (const std::string& unit : scan_project_sources(folder)) {
        const std::string absolute =
            project::resolve_relative_path(folder, unit);
        const std::string relative =
            relative_to_root(editor.location.root, absolute);
        if (relative.empty()) {
            ++outside;
            continue;
        }
        const std::string normalized =
            project::normalize_relative_path(relative);
        if (normalized.empty()) {
            continue;
        }
        if (list_contains_normalized(profile->sources.exclude, normalized)) {
            ++excluded;
            continue;
        }
        if (list_contains_normalized(editor.draft.sources, normalized) ||
            list_contains_normalized(profile->sources.add, normalized)) {
            ++known;
            continue;
        }
        profile->sources.add.push_back(relative);
        ++added;
    }
    if (added == 0) {
        if (outside > 0) {
            editor.error =
                "the selected folder is outside the project root; external "
                "sources need an explicit external entry";
        } else if (excluded > 0) {
            editor.error = "the selected folder's sources are excluded for " +
                           id + "; select an exclusion row and use INCLUDE";
        } else if (known > 0) {
            editor.error =
                "the selected folder holds only sources already in the shared "
                "list or added for " +
                id;
        } else {
            editor.error = "the selected folder holds no new supported sources";
        }
        return;
    }
    int additions = 0;
    for (const std::string& entry : profile->sources.add) {
        if (!project::normalize_relative_path(entry).empty()) {
            ++additions;
        }
    }
    editor.target_source_selected = additions - 1;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_target_remove_source() {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::vector<TargetSourceRow> entries = editor_target_source_entries();
    const int selected = editor.target_source_selected;
    if (selected < 0 || selected >= static_cast<int>(entries.size()) ||
        entries[static_cast<std::size_t>(selected)].kind !=
            TargetSourceRow::Kind::Add) {
        editor.error = "target sources: select a target addition to remove";
        recompute_layout();
        return;
    }
    const std::string path =
        project::normalize_relative_path(entries[static_cast<std::size_t>(
            selected)].path);
    for (auto it = profile->sources.add.begin();
         it != profile->sources.add.end(); ++it) {
        if (project::normalize_relative_path(*it) == path) {
            profile->sources.add.erase(it);
            break;
        }
    }
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_target_move_source(int delta) {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::vector<TargetSourceRow> entries = editor_target_source_entries();
    const int selected = editor.target_source_selected;
    if (selected < 0 || selected >= static_cast<int>(entries.size()) ||
        entries[static_cast<std::size_t>(selected)].kind !=
            TargetSourceRow::Kind::Add) {
        editor.error = "target sources: select a target addition to reorder";
        recompute_layout();
        return;
    }
    const std::string path =
        project::normalize_relative_path(entries[static_cast<std::size_t>(
            selected)].path);
    int index = -1;
    for (std::size_t candidate = 0; candidate < profile->sources.add.size();
         ++candidate) {
        if (project::normalize_relative_path(profile->sources.add[candidate]) ==
            path) {
            index = static_cast<int>(candidate);
            break;
        }
    }
    if (index < 0) {
        return;
    }
    const int destination = index + delta;
    if (destination < 0 ||
        destination >= static_cast<int>(profile->sources.add.size())) {
        return;
    }
    std::swap(profile->sources.add[static_cast<std::size_t>(index)],
              profile->sources.add[static_cast<std::size_t>(destination)]);
    int addition_row = 0;
    for (int earlier = 0; earlier < destination; ++earlier) {
        if (!project::normalize_relative_path(
                 profile->sources.add[static_cast<std::size_t>(earlier)])
                 .empty()) {
            ++addition_row;
        }
    }
    editor.target_source_selected = addition_row;
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_target_exclude_source() {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::vector<TargetSourceRow> entries = editor_target_source_entries();
    const int selected = editor.target_source_selected;
    if (selected < 0 || selected >= static_cast<int>(entries.size()) ||
        entries[static_cast<std::size_t>(selected)].kind !=
            TargetSourceRow::Kind::Effective ||
        !entries[static_cast<std::size_t>(selected)].from_shared) {
        editor.error =
            "target sources: select an effective shared source to exclude";
        recompute_layout();
        return;
    }
    const TargetSourceRow& row = entries[static_cast<std::size_t>(selected)];
    const std::string path = project::normalize_relative_path(row.path);
    if (path.empty() ||
        list_contains_normalized(profile->sources.exclude, path)) {
        recompute_layout();
        return;
    }
    profile->sources.exclude.push_back(row.path);
    int additions = 0;
    for (const std::string& entry : profile->sources.add) {
        if (!project::normalize_relative_path(entry).empty()) {
            ++additions;
        }
    }
    int exclusions = 0;
    for (const std::string& entry : profile->sources.exclude) {
        if (!project::normalize_relative_path(entry).empty()) {
            ++exclusions;
        }
    }
    editor.target_source_selected = additions + exclusions - 1;
    project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_target_include_source() {
    project::TargetProfile* profile = editor_profile();
    if (profile == nullptr) {
        return;
    }
    const std::vector<TargetSourceRow> entries = editor_target_source_entries();
    const int selected = editor.target_source_selected;
    if (selected < 0 || selected >= static_cast<int>(entries.size()) ||
        entries[static_cast<std::size_t>(selected)].kind !=
            TargetSourceRow::Kind::Exclude) {
        editor.error =
            "target sources: select an excluded shared source to include";
        recompute_layout();
        return;
    }
    const std::string path =
        project::normalize_relative_path(entries[static_cast<std::size_t>(
            selected)].path);
    for (auto it = profile->sources.exclude.begin();
         it != profile->sources.exclude.end(); ++it) {
        if (project::normalize_relative_path(*it) == path) {
            profile->sources.exclude.erase(it);
            break;
        }
    }
    project_editor_validate();
    recompute_layout();
}

bool DebuggerSurface::Impl::project_editor_save() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        return false;
    }
    project::Diagnostics diagnostics;
    std::string error;
    if (!host->save_project(editor.draft, editor.location, diagnostics, error)) {
        if (diagnostics.has_errors()) {
            editor.diagnostics = std::move(diagnostics);
            editor.error = first_project_error_text(editor.diagnostics);
        } else {
            editor.error =
                error.empty() ? "cannot save the project" : error;
        }
        recompute_layout();
        return false;
    }
    editor.saved = editor.draft;
    editor.error.clear();
    editor.build_status =
        "saved " + std::string(project::kProjectFileName);
    recompute_layout();
    return true;
}

bool DebuggerSurface::Impl::project_editor_save_as() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::string root;
    std::string pick_error;
    if (!host->choose_folder_dialog(root, pick_error)) {
        if (!pick_error.empty()) {
            editor.error = pick_error;
            recompute_layout();
        }
        return false;
    }
    if (root.empty()) {
        editor.error = "save as: choose a project folder";
        recompute_layout();
        return false;
    }
    project::Diagnostics diagnostics =
        validate_editor_draft(editor.draft, root);
    if (diagnostics.has_errors()) {
        editor.diagnostics = std::move(diagnostics);
        editor.error = first_project_error_text(editor.diagnostics);
        recompute_layout();
        return false;
    }
    project::ProjectLocation location;
    std::string error;
    if (!host->save_project_as(editor.draft, root, location, diagnostics,
                               error)) {
        if (diagnostics.has_errors()) {
            editor.diagnostics = std::move(diagnostics);
            editor.error = first_project_error_text(editor.diagnostics);
        } else {
            editor.error = error.empty() ? "cannot save the project" : error;
        }
        recompute_layout();
        return false;
    }
    editor.location = location;
    editor.saved = editor.draft;
    editor.error.clear();
    editor.build_status = "saved as " + display_folder(location.root);
    project_editor_validate();
    recompute_layout();
    return true;
}

void DebuggerSurface::Impl::repaint_now() {
    if (repaint_callback) {
        repaint_callback();
    }
}

void DebuggerSurface::Impl::project_editor_apply_progress(
    std::string_view progress) {
    if (progress.empty()) {
        return;
    }
    editor.build_log.append(progress);
    if (editor.build_log.back() != '\n') {
        editor.build_log.push_back('\n');
    }
    std::string_view tail = progress;
    while (!tail.empty() && (tail.back() == '\n' || tail.back() == '\r')) {
        tail.remove_suffix(1);
    }
    const std::size_t line_start = tail.find_last_of("\r\n");
    const std::string_view last =
        line_start == std::string_view::npos ? tail : tail.substr(line_start + 1);
    if (last.empty()) {
        return;
    }
    // Command lines are complete in the log; the status line keeps the
    // preceding `compiling <unit>` / `linking <image>` label readable.
    if (last.rfind("> ", 0) == 0) {
        recompute_layout();
        repaint_now();
        return;
    }
    const bool external =
        editor.build_action == ProjectEditorState::BuildAction::External;
    editor.build_status =
        (external ? "external: " : "building: ") + std::string(last);
    recompute_layout();
    repaint_now();
}

void DebuggerSurface::Impl::project_editor_run_build(bool clean,
                                                     bool all_targets) {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        editor.build_status = "not built: fix the field errors first";
        return;
    }
    std::vector<std::string> targets;
    if (all_targets) {
        targets = enabled_target_ids(editor.draft);
    } else {
        const std::string id = editor_target_id();
        if (!id.empty()) {
            targets.push_back(id);
        }
    }
    if (targets.empty()) {
        editor.error = "targets: enable at least one target";
        editor.build_status = "nothing to build";
        recompute_layout();
        return;
    }

    // The action stays highlighted and the LOG stays open while the synchronous
    // host call runs. The progress sink below updates the last command line and
    // asks the windowed host to repaint, so the Build tab is live rather than
    // looking frozen until the call returns.
    editor.build_action = clean
                              ? ProjectEditorState::BuildAction::Clean
                              : (all_targets
                                     ? ProjectEditorState::BuildAction::BuildAll
                                     : ProjectEditorState::BuildAction::Build);
    editor.build_running = true;
    editor.build_log.clear();
    editor.build_log_scroll = 0;
    editor.build_log_open = false;
    editor.build_status = clean ? "cleaning" : "building";
    for (const std::string& target : targets) {
        editor.build_status += " " + target;
    }
    editor.build_status += "...";
    recompute_layout();
    repaint_now();

    host->set_project_build_progress(
        [this](std::string_view progress) {
            project_editor_apply_progress(progress);
        });

    std::vector<ProjectBuildStatus> results;
    std::string error;
    host->build_project(editor.draft, editor.location, targets, clean, results,
                        error);
    host->set_project_build_progress({});
    editor.build_running = false;
    editor.build_action = ProjectEditorState::BuildAction::None;
    editor.build_results = results;
    editor.build_error = error;
    if (results.empty()) {
        editor.error = error.empty() ? "the project build produced no result"
                                     : error;
        editor.build_status = "nothing was built";
        recompute_layout();
        return;
    }
    int succeeded = 0;
    for (const ProjectBuildStatus& status : results) {
        if (status.ok) {
            ++succeeded;
        }
        if (clean) {
            if (status.ok) {
                editor.last_good_images.erase(status.target);
            }
        } else if (status.ok) {
            editor.last_good_images[status.target] = status.image;
        }
    }
    editor.error = error;
    const int failed = static_cast<int>(results.size()) - succeeded;
    editor.build_status =
        std::string(clean ? "clean" : "build") + ": " +
        std::to_string(succeeded) + " ok, " + std::to_string(failed) + " failed";
    editor.build_log.clear();
    if (!error.empty()) {
        editor.build_log += error + "\n";
    }
    for (const ProjectBuildStatus& status : results) {
        editor.build_log += status.target + ": " +
                            (status.ok ? "ok" : "failed") + "\n";
        if (!status.error.empty()) {
            editor.build_log += status.error + "\n";
        }
        if (!status.log.empty()) {
            editor.build_log += status.log;
            if (editor.build_log.back() != '\n') {
                editor.build_log.push_back('\n');
            }
        }
    }
    editor.build_log_scroll = 0;
    editor.build_log_open = failed > 0 && !editor.build_log.empty();
    // Load-after-build: a successful native build of the active target replaces
    // the debug session's program, so BUILD and BUILD ALL reach the same state a
    // --build CLI run does. A clean loads nothing, a failed build keeps the last
    // good image (and the session's current program) untouched.
    if (!clean) {
        // Capture the requested target before the auto-load: a fallback selects
        // the loaded target in the editor, so the comparison below has to name
        // what BUILD ALL actually asked for.
        const std::string requested = editor_target_id();
        const ProjectAutoLoad loaded = project_editor_auto_load(requested);
        if (!loaded.image.empty()) {
            // A load that fixed another machine names that target in the status;
            // a success on the selected target keeps the existing image-only
            // phrasing (the image path already carries the target directory).
            editor.build_status += requested == loaded.target
                                       ? "; loaded " + loaded.image
                                       : "; loaded " + loaded.target + " " +
                                             loaded.image;
        }
    }
    recompute_layout();
}

// The image a successful build reported is loaded through the normal host load
// path, which is what makes BUILD and BUILD ALL usable without a separate LOAD.
// The selected target is preferred. If it was not requested or failed while
// another requested target succeeded, load that successful image instead: a
// Build All run that produced a usable binary should not leave the debugger
// empty just because the selected target could not build. Such a fallback also
// switches the active target and the editor's Target selection, because the load
// fixed another machine; a successful selected target never switches.
DebuggerSurface::Impl::ProjectAutoLoad
DebuggerSurface::Impl::project_editor_auto_load(const std::string& target) {
    const auto load = [&](const ProjectBuildStatus& status) {
        const std::string absolute =
            project::resolve_relative_path(editor.location.root, status.image);
        std::string load_error;
        if (host->load_project_image(absolute, load_error)) {
            return status.image;
        }
        editor.build_error =
            load_error.empty() ? "the built image could not be loaded"
                               : load_error;
        return std::string{};
    };
    for (const ProjectBuildStatus& status : editor.build_results) {
        if (status.target != target) {
            continue;
        }
        if (status.ok && !status.clean && !status.image.empty()) {
            const std::string image = load(status);
            if (!image.empty()) {
                return ProjectAutoLoad{status.target, image};
            }
        }
        break;
    }
    for (const ProjectBuildStatus& status : editor.build_results) {
        if (!status.target.empty() && status.target != target && status.ok &&
            !status.clean && !status.image.empty()) {
            const std::string image = load(status);
            if (!image.empty()) {
                // The loaded image is another target's machine: the window
                // title and the settings target section follow the active target,
                // and the editor selects it so its Target row names the image.
                project_editor_select_target(status.target);
                host->note_active_target(status.target);
                return ProjectAutoLoad{status.target, image};
            }
        }
    }
    return {};
}

void DebuggerSurface::Impl::project_editor_select_target(
    const std::string& target) {
    if (target.empty()) {
        return;
    }
    const std::vector<std::string> ids = enabled_target_ids(editor.draft);
    const auto found = std::find(ids.begin(), ids.end(), target);
    if (found == ids.end()) {
        return;
    }
    editor.target_cursor = static_cast<int>(found - ids.begin());
    // The per-target source-override rows belong to the previously selected
    // profile; start that selection over instead of reinterpreting the index.
    editor.target_source_selected = -1;
    editor.target_source_scroll = 0;
}

// --- LOAD/OPEN external-project trust (Phase 4A) ----------------------------
//
// LOAD/OPEN may pick a `.krproj` whose project declares an external build
// command. That command is arbitrary code from a document, so the host refuses to
// run it before the user has seen the resolved argv and trusted it, exactly like
// the project editor's Build tab. The host reports the waiting load; the surface
// shows the card, and only TRUST & RUN calls the host again to record the trust
// and complete the build and load. CANCEL drops the request and changes nothing.

bool DebuggerSurface::Impl::project_load_confirm_begin() {
    ProjectLoadConfirmation request = host->pending_project_load();
    if (!request.pending) {
        return false;
    }
    load_confirm = ProjectLoadConfirmState{};
    load_confirm.visible = true;
    load_confirm.focus = 0;
    load_confirm.request = std::move(request);
    // The waiting confirmation owns the screen; a background failure message
    // would only distract from the decision.
    error_text.clear();
    chooser_message.clear();
    chooser_message_error = false;
    load_notice.clear();
    recompute_layout();
    return true;
}

void DebuggerSurface::Impl::project_load_confirm_trust() {
    if (!load_confirm.visible) {
        return;
    }
    // The host records the trust and completes the build/load; the surface never
    // executes the command itself.
    const std::string target = load_confirm.request.target;
    std::string error;
    const bool confirmed = host->confirm_project_load(error);
    load_confirm = ProjectLoadConfirmState{};
    if (!confirmed) {
        error_text = error.empty() ? "the external build command was not trusted"
                                   : error;
        recompute_layout();
        return;
    }
    clear_build_error();
    // The confirmed load fixed its machine: name it, so the status bar and the
    // window title agree with the image on screen.
    const std::string loaded = host->active_target();
    const std::string named = loaded.empty() ? target : loaded;
    if (!named.empty()) {
        load_notice = "loaded " + named;
    }
    error_text.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::project_load_confirm_cancel() {
    if (!load_confirm.visible) {
        return;
    }
    load_confirm = ProjectLoadConfirmState{};
    host->cancel_project_load();
    // Cancelling runs nothing and leaves the session's program untouched.
    load_notice.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::note_load_result(const std::string& before_target) {
    const std::string loaded = host->active_target();
    load_notice.clear();
    if (!loaded.empty() && loaded != before_target) {
        load_notice = "loaded " + loaded;
    }
}

void DebuggerSurface::Impl::draw_project_load_confirm(Canvas& canvas) {
    if (!load_confirm.visible) {
        return;
    }
    const ProjectLoadConfirmation& request = load_confirm.request;
    const Rect card = layout.load_confirm_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kBad);
    canvas.text(card.x + 24, card.y + 20, "RUN EXTERNAL PROJECT BUILD?",
                ui::theme::kText, FontRole::UiBold);
    canvas.text(
        card.x + 24, card.y + 46,
        clip("LOAD/OPEN picked a project whose build command is arbitrary code "
             "from the document.",
             card.width - 48, FontRole::MonoSmall),
        ui::theme::kDim, FontRole::MonoSmall);
    canvas.text(
        card.x + 24, card.y + 66,
        clip("project: " + request.name + "   target: " + request.target,
             card.width - 48, FontRole::MonoSmall),
        ui::theme::kStats, FontRole::MonoSmall);
    canvas.text(card.x + 24, card.y + 86, "argv (no shell):", ui::theme::kAccent,
                FontRole::MonoSmall);
    constexpr std::size_t kMaxArgvLines = 3;
    int y = card.y + 106;
    for (std::size_t index = 0; index < request.command.argv.size(); ++index) {
        if (index == kMaxArgvLines) {
            canvas.text(card.x + 24, y,
                        "... (+" +
                            std::to_string(request.command.argv.size() -
                                           kMaxArgvLines) +
                            " more)",
                        ui::theme::kDim, FontRole::MonoSmall);
            break;
        }
        canvas.text(card.x + 24, y,
                    clip("  " + request.command.argv[index], card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        y += 18;
    }
    if (!request.command.image.empty()) {
        canvas.text(card.x + 24, card.y + 166,
                    clip("image: " + request.command.image, card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
    }
    canvas.text(card.x + 24, card.y + 186,
                "TRUST & RUN records the trust, builds and loads; CANCEL runs "
                "nothing.",
                ui::theme::kBad, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.load_confirm_trust, "TRUST & RUN",
                        load_confirm.focus == 0);
    draw_chooser_button(canvas, layout.load_confirm_cancel, "CANCEL",
                        load_confirm.focus == 1);
}

bool DebuggerSurface::Impl::project_load_confirm_key(
    const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        project_load_confirm_cancel();
        return true;
    }
    if (event.key == platform::key::Tab ||
        event.key == platform::key::Left ||
        event.key == platform::key::Right) {
        load_confirm.focus = (load_confirm.focus + 1) % 2;
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::Enter) {
        if (load_confirm.focus == 0) {
            project_load_confirm_trust();
        } else {
            project_load_confirm_cancel();
        }
        return true;
    }
    return true;  // the card is modal
}

void DebuggerSurface::Impl::project_load_confirm_click(
    const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.load_confirm_trust.contains(event.x, event.y)) {
        project_load_confirm_trust();
        return;
    }
    if (layout.load_confirm_cancel.contains(event.x, event.y)) {
        project_load_confirm_cancel();
    }
}

// --- External project build (Phase 4A) -------------------------------------
//
// The external command is arbitrary code named by a document, so it never runs
// from a click: the host first resolves its argv (without executing it), the
// surface shows that argv in the confirmation card, and only TRUST & RUN records
// the host's session trust and executes the command. Cancelling runs nothing.

void DebuggerSurface::Impl::project_editor_refresh_external() {
    editor.external = ProjectExternalBuild{};
    editor.external_error.clear();
    editor.external_confirm = false;
    if (!editor.draft.build.has_value()) {
        return;
    }
    std::string error;
    if (!host->project_external_build(editor.draft, editor.location,
                                      editor.external, error)) {
        editor.external = ProjectExternalBuild{};
        editor.external_error = error.empty()
                                    ? "cannot resolve the external build command"
                                    : error;
        return;
    }
    if (!editor.external.available) {
        editor.external = ProjectExternalBuild{};
    }
}

void DebuggerSurface::Impl::project_editor_request_external_build() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        editor.build_status = "not built: fix the field errors first";
        return;
    }
    if (!editor.draft.build.has_value()) {
        editor.error = "the project declares no external build command";
        recompute_layout();
        return;
    }
    project_editor_refresh_external();
    if (!editor.external_error.empty()) {
        editor.error = "external build: " + editor.external_error;
        editor.build_status = "external: the command could not be resolved";
        recompute_layout();
        return;
    }
    if (!editor.external.available || editor.external.argv.empty()) {
        editor.error = "the project declares no external build command";
        recompute_layout();
        return;
    }
    if (editor.external.confirmed) {
        // This session already trusted the command, so it runs without a second
        // prompt; the Build tab still shows the argv it will run.
        project_editor_run_external_build();
        return;
    }
    editor.external_confirm = true;
    editor.external_focus = 0;
    editor.build_status = "external: waiting for confirmation";
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_run_external_build() {
    editor.external_confirm = false;
    // Reaching this method means the confirmation (or an earlier session trust)
    // accepted the command; keep the displayed trust state in step.
    editor.external.confirmed = true;
    const std::string target = editor_target_id();
    if (target.empty()) {
        editor.error = "targets: enable at least one target";
        editor.build_status = "external: nothing to build";
        recompute_layout();
        return;
    }
    editor.build_action = ProjectEditorState::BuildAction::External;
    editor.build_running = true;
    editor.build_log.clear();
    editor.build_log_scroll = 0;
    editor.build_log_open = false;
    editor.build_status = "external: building " + target + "...";
    recompute_layout();
    repaint_now();
    host->set_project_build_progress(
        [this](std::string_view progress) {
            project_editor_apply_progress(progress);
        });
    std::vector<ProjectBuildStatus> results;
    std::string error;
    const bool ok = host->build_project_external(editor.draft, editor.location,
                                                 target, results, error);
    host->set_project_build_progress({});
    editor.build_running = false;
    editor.build_action = ProjectEditorState::BuildAction::None;
    editor.build_results = results;
    editor.build_error = error;
    if (!ok || results.empty()) {
        editor.error = error.empty() ? "the external build produced no result"
                                     : error;
        editor.build_status = "external: the command did not run";
        recompute_layout();
        return;
    }
    int succeeded = 0;
    for (const ProjectBuildStatus& status : results) {
        if (status.ok) {
            ++succeeded;
            editor.last_good_images[status.target] = status.image;
        }
    }
    const int failed = static_cast<int>(results.size()) - succeeded;
    editor.error = error;
    editor.build_status = "external: " + std::to_string(succeeded) + " ok, " +
                          std::to_string(failed) + " failed";
    editor.build_log.clear();
    if (!error.empty()) {
        editor.build_log += error + "\n";
    }
    for (const ProjectBuildStatus& status : results) {
        editor.build_log += status.target + ": " +
                            (status.ok ? "ok" : "failed") + "\n";
        if (!status.error.empty()) {
            editor.build_log += status.error + "\n";
        }
        if (!status.log.empty()) {
            editor.build_log += status.log;
            if (editor.build_log.back() != '\n') {
                editor.build_log.push_back('\n');
            }
        }
    }
    editor.build_log_scroll = 0;
    editor.build_log_open = failed > 0 && !editor.build_log.empty();
    const ProjectAutoLoad loaded = project_editor_auto_load(target);
    if (!loaded.image.empty()) {
        editor.build_status += loaded.target == target
                                   ? "; loaded " + loaded.image
                                   : "; loaded " + loaded.target + " " +
                                         loaded.image;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (editor.build_log_open) {
        if (layout.project_editor_log_copy.contains(event.x, event.y)) {
            if (!host->set_clipboard_text(editor.build_log)) {
                editor.build_status = "build log: clipboard unavailable";
            } else {
                editor.build_status = "build log copied";
            }
            recompute_layout();
            return;
        }
        if (layout.project_editor_log_close.contains(event.x, event.y)) {
            editor.build_log_open = false;
            recompute_layout();
        }
        return;
    }
    if (editor.confirm) {
        // A window-close request raised this card: the decision also answers the
        // window close, so DISCARD/SAVE asks the event loop to quit.
        const auto finish_close = [this]() {
            const bool quit = quit_after_editor_close;
            close_project_editor();
            quit_requested = quit;
        };
        if (layout.project_editor_confirm_save.contains(event.x, event.y)) {
            if (project_editor_save()) {
                finish_close();
            }
            return;
        }
        if (layout.project_editor_confirm_discard.contains(event.x, event.y)) {
            finish_close();
            return;
        }
        if (layout.project_editor_confirm_cancel.contains(event.x, event.y)) {
            editor.confirm = false;
            quit_after_editor_close = false;
            recompute_layout();
        }
        return;
    }
    if (editor.external_confirm) {
        if (layout.project_editor_external_trust.contains(event.x, event.y)) {
            std::string error;
            if (!host->confirm_project_external_build(editor.draft,
                                                      editor.location, error)) {
                editor.external_confirm = false;
                editor.error = error.empty()
                                   ? "the external build command was not trusted"
                                   : error;
                editor.build_status = "external: not trusted; nothing ran";
                recompute_layout();
                return;
            }
            project_editor_run_external_build();
            return;
        }
        if (layout.project_editor_external_cancel.contains(event.x, event.y)) {
            editor.external_confirm = false;
            editor.build_status = "external: cancelled; nothing ran";
            recompute_layout();
        }
        return;
    }
    for (std::size_t index = 0; index < layout.project_editor_tabs.size();
         ++index) {
        if (!layout.project_editor_tabs[index].contains(event.x, event.y)) {
            continue;
        }
        if (editor.editing) {
            project_editor_commit_edit();
        }
        editor.tab = static_cast<int>(index);
        editor.editing = false;
        editor.edit_field = -1;
        editor.edit_buffer.clear();
        project_editor_validate();
        if (editor.tab == 4) {
            // Entering BUILD resolves the external command for display only; no
            // command runs until the user trusts it.
            project_editor_refresh_external();
        }
        recompute_layout();
        return;
    }
    if (layout.project_editor_save.contains(event.x, event.y)) {
        project_editor_save();
        return;
    }
    if (layout.project_editor_save_as.contains(event.x, event.y)) {
        project_editor_save_as();
        return;
    }
    if (layout.project_editor_debug.contains(event.x, event.y)) {
        project_editor_request_close();
        return;
    }
    if (layout.project_editor_cancel.contains(event.x, event.y)) {
        project_editor_request_close();
        return;
    }

    // Any row click settles an in-progress edit; a click on the edited row then
    // re-opens it with its committed value.
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (editor.tab == 0) {
        for (int index = 0; index < 3; ++index) {
            if (layout.project_editor_rows[static_cast<std::size_t>(index)]
                    .contains(event.x, event.y)) {
                editor.general_field = index;
                project_editor_begin_edit(index);
                return;
            }
        }
        return;
    }
    if (editor.tab == 1) {
        if (layout.project_editor_add_files.contains(event.x, event.y)) {
            project_editor_add_sources();
            return;
        }
        if (layout.project_editor_add_folder.contains(event.x, event.y)) {
            project_editor_add_folder();
            return;
        }
        if (layout.project_editor_remove.contains(event.x, event.y)) {
            project_editor_remove_source();
            return;
        }
        if (layout.project_editor_move_up.contains(event.x, event.y)) {
            project_editor_move_source(-1);
            return;
        }
        if (layout.project_editor_move_down.contains(event.x, event.y)) {
            project_editor_move_source(1);
            return;
        }
        for (int index = 0; index < layout.project_editor_row_count; ++index) {
            if (layout.project_editor_rows[static_cast<std::size_t>(index)]
                    .contains(event.x, event.y)) {
                editor.source_selected = index;
                editor.source_cursor = index;
                recompute_layout();
                return;
            }
        }
        return;
    }
    if (editor.tab == 2) {
        for (int index = 0; index < 3; ++index) {
            if (layout.project_editor_target_checks[static_cast<std::size_t>(
                    index)]
                    .contains(event.x, event.y)) {
                editor.target_row = index;
                project_editor_toggle_target(index);
                return;
            }
        }
        // Clicking the rest of an enabled target's row selects it: the override
        // rows below switch to that target's profile.
        const std::vector<std::string>& target_ids = project::target_ids();
        for (int index = 0; index < 3; ++index) {
            if (!layout.project_editor_rows[static_cast<std::size_t>(index)]
                     .contains(event.x, event.y)) {
                continue;
            }
            editor.target_row = index;
            if (editor.draft.targets.find(target_ids[static_cast<std::size_t>(
                    index)]) != editor.draft.targets.end()) {
                int enabled_index = 0;
                for (int earlier = 0; earlier < index; ++earlier) {
                    if (editor.draft.targets.find(
                            target_ids[static_cast<std::size_t>(earlier)]) !=
                        editor.draft.targets.end()) {
                        ++enabled_index;
                    }
                }
                editor.target_cursor = enabled_index;
            }
            // Switching the selected target switches the profile the source
            // overrides edit, so the section's selection starts over.
            editor.target_source_selected = -1;
            editor.target_source_scroll = 0;
            recompute_layout();
            return;
        }
        if (editor_profile() == nullptr) {
            return;
        }
        for (int field = 0; field <= static_cast<int>(TargetField::Defines);
             ++field) {
            const int row = 3 + field;
            if (row >= layout.project_editor_row_count ||
                !layout.project_editor_rows[static_cast<std::size_t>(row)]
                     .contains(event.x, event.y)) {
                continue;
            }
            editor.target_row = row;
            if (field == static_cast<int>(TargetField::FarCalls)) {
                project::TargetProfile* profile = editor_profile();
                if (profile != nullptr) {
                    profile->far_calls = !profile->far_calls;
                }
                project_editor_validate();
                recompute_layout();
            } else {
                project_editor_begin_edit(field);
            }
            return;
        }
        // The source-override strip sits above its rows; a click runs the action
        // on the section's current selection.
        if (layout.project_editor_target_add_file.contains(event.x, event.y)) {
            project_editor_target_add_sources();
            return;
        }
        if (layout.project_editor_target_add_folder.contains(event.x, event.y)) {
            project_editor_target_add_folder();
            return;
        }
        if (layout.project_editor_target_remove.contains(event.x, event.y)) {
            project_editor_target_remove_source();
            return;
        }
        if (layout.project_editor_target_move_up.contains(event.x, event.y)) {
            project_editor_target_move_source(-1);
            return;
        }
        if (layout.project_editor_target_move_down.contains(event.x, event.y)) {
            project_editor_target_move_source(1);
            return;
        }
        if (layout.project_editor_target_exclude.contains(event.x, event.y)) {
            project_editor_target_exclude_source();
            return;
        }
        if (layout.project_editor_target_include.contains(event.x, event.y)) {
            project_editor_target_include_source();
            return;
        }
        // A source-override row maps through the section's scroll window to its
        // combined additions / exclusions / effective entry.
        for (int index = 10; index < layout.project_editor_row_count; ++index) {
            if (!layout.project_editor_rows[static_cast<std::size_t>(index)]
                     .contains(event.x, event.y)) {
                continue;
            }
            editor.target_source_selected =
                editor.target_source_scroll + (index - 10);
            editor.target_row = index;
            recompute_layout();
            return;
        }
        return;
    }
    if (editor.tab == 3) {
        if (editor_profile() == nullptr) {
            return;
        }
        for (int index = 0; index < layout.project_editor_row_count; ++index) {
            if (!layout.project_editor_rows[static_cast<std::size_t>(index)]
                     .contains(event.x, event.y)) {
                continue;
            }
            editor.library_row = index;
            switch (static_cast<LibraryRow>(index)) {
            case LibraryRow::Target:
                project_editor_next_library_target();
                return;
            case LibraryRow::RuntimeMode:
            case LibraryRow::LibrariesMode:
                project_editor_toggle_library_mode(index);
                return;
            case LibraryRow::RuntimeUnits:
            case LibraryRow::LibraryObjects:
                project_editor_begin_edit(index);
                return;
            default:
                recompute_layout();
                return;
            }
        }
        return;
    }
    if (editor.tab == 4) {
        if (layout.project_editor_build.contains(event.x, event.y)) {
            project_editor_run_build(false, false);
            return;
        }
        if (layout.project_editor_build_all.contains(event.x, event.y)) {
            project_editor_run_build(false, true);
            return;
        }
        if (layout.project_editor_clean.contains(event.x, event.y)) {
            project_editor_run_build(true, true);
            return;
        }
        if (!layout.project_editor_external.empty() &&
            layout.project_editor_external.contains(event.x, event.y)) {
            project_editor_request_external_build();
            return;
        }
        if (!layout.project_editor_log_button.empty() &&
            layout.project_editor_log_button.contains(event.x, event.y)) {
            editor.build_log_open = true;
            editor.build_log_scroll = 0;
            recompute_layout();
            return;
        }
    }
}

bool DebuggerSurface::Impl::project_editor_key(const platform::Event& event) {
    if (editor.build_log_open) {
        if (event.key == platform::key::Escape) {
            editor.build_log_open = false;
            recompute_layout();
            return true;
        }
        if (event.control &&
            (event.character == 'c' || event.character == 'C' ||
             event.key == 'C')) {
            if (!host->set_clipboard_text(editor.build_log)) {
                editor.build_status = "build log: clipboard unavailable";
            } else {
                editor.build_status = "build log copied";
            }
            recompute_layout();
            return true;
        }
        const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
        const int visible_lines =
            std::max(1, layout.project_editor_log_content.height / line_step);
        const int line_count = static_cast<int>(
            wrap_log_lines(editor.build_log,
                           layout.project_editor_log_content.width - 16,
                           FontRole::MonoSmall)
                .size());
        const int max_scroll = std::max(0, line_count - visible_lines);
        if (event.key == platform::key::PageUp ||
            event.key == platform::key::Up) {
            editor.build_log_scroll =
                std::max(0, editor.build_log_scroll - visible_lines);
            return true;
        }
        if (event.key == platform::key::PageDown ||
            event.key == platform::key::Down) {
            editor.build_log_scroll =
                std::min(max_scroll, editor.build_log_scroll + visible_lines);
            return true;
        }
        if (event.key == platform::key::Home) {
            editor.build_log_scroll = 0;
            return true;
        }
        if (event.key == platform::key::End) {
            editor.build_log_scroll = max_scroll;
            return true;
        }
        return true;
    }
    if (editor.confirm) {
        if (event.key == platform::key::Escape) {
            editor.confirm = false;
            quit_after_editor_close = false;
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Tab ||
            event.key == platform::key::Left) {
            editor.confirm_focus = (editor.confirm_focus + 2) % 3;
            return true;
        }
        if (event.key == platform::key::Right) {
            editor.confirm_focus = (editor.confirm_focus + 1) % 3;
            return true;
        }
        if (event.key == platform::key::Enter) {
            const auto finish_close = [this]() {
                const bool quit = quit_after_editor_close;
                close_project_editor();
                quit_requested = quit;
            };
            if (editor.confirm_focus == 0) {
                if (project_editor_save()) {
                    finish_close();
                }
            } else if (editor.confirm_focus == 1) {
                finish_close();
            } else {
                editor.confirm = false;
                quit_after_editor_close = false;
                recompute_layout();
            }
            return true;
        }
        return true;
    }
    if (editor.external_confirm) {
        if (event.key == platform::key::Escape) {
            editor.external_confirm = false;
            editor.build_status = "external: cancelled; nothing ran";
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Tab ||
            event.key == platform::key::Left ||
            event.key == platform::key::Right) {
            editor.external_focus = (editor.external_focus + 1) % 2;
            return true;
        }
        if (event.key == platform::key::Enter) {
            if (editor.external_focus == 0) {
                std::string error;
                if (!host->confirm_project_external_build(
                        editor.draft, editor.location, error)) {
                    editor.external_confirm = false;
                    editor.error =
                        error.empty() ? "the external build command was not trusted"
                                      : error;
                    editor.build_status = "external: not trusted; nothing ran";
                    recompute_layout();
                    return true;
                }
                project_editor_run_external_build();
            } else {
                editor.external_confirm = false;
                editor.build_status = "external: cancelled; nothing ran";
                recompute_layout();
            }
            return true;
        }
        return true;
    }
    if (editor.editing) {
        if (event.key == platform::key::Escape) {
            project_editor_cancel_edit();
            return true;
        }
        if (event.key == platform::key::Enter) {
            project_editor_commit_edit();
            return true;
        }
        if (event.key == platform::key::Backspace) {
            if (!editor.edit_buffer.empty()) {
                editor.edit_buffer.pop_back();
                recompute_layout();
            }
            return true;
        }
        const int character = event_character(event);
        if (character >= 32 && character < 127) {
            editor.edit_buffer.push_back(static_cast<char>(character));
            recompute_layout();
        }
        return true;
    }
    if (event.key == platform::key::Escape) {
        project_editor_request_close();
        return true;
    }
    if (event.key == platform::key::Tab) {
        editor.tab = (editor.tab + 1) % 5;
        editor.editing = false;
        editor.edit_field = -1;
        project_editor_validate();
        if (editor.tab == 4) {
            project_editor_refresh_external();
        }
        recompute_layout();
        return true;
    }
    if (editor.tab == 0) {
        if (event.key == platform::key::Up || event.key == platform::key::Down) {
            editor.general_field = (editor.general_field + 2) % 3;
            return true;
        }
        if (event.key == platform::key::Enter) {
            project_editor_begin_edit(editor.general_field);
            return true;
        }
        return true;
    }
    if (editor.tab == 1) {
        const int count = static_cast<int>(editor.draft.sources.size());
        if (count == 0) {
            return true;
        }
        if (event.key == platform::key::Up) {
            editor.source_cursor = std::max(0, editor.source_cursor - 1);
            editor.source_selected = editor.source_cursor;
            return true;
        }
        if (event.key == platform::key::Down) {
            editor.source_cursor =
                std::min(count - 1, editor.source_cursor + 1);
            editor.source_selected = editor.source_cursor;
            return true;
        }
        if (event.key == platform::key::Delete ||
            event.key == platform::key::Backspace) {
            project_editor_remove_source();
            return true;
        }
        return true;
    }
    if (editor.tab == 2) {
        const bool has_profile = editor_profile() != nullptr;
        const int source_count =
            has_profile
                ? static_cast<int>(editor_target_source_entries().size())
                : 0;
        // Rows 0..2 are the target checks, 3..9 the profile rows, and 10+ the
        // source-override rows. The latter are a scroll window over a combined
        // additions/exclusions/effective list, so the highlight row is derived
        // from the selected entry rather than stored separately.
        const auto sync_target_source_row = [this]() {
            if (editor.target_source_selected >= 0) {
                editor.target_row = 10 + (editor.target_source_selected -
                                          editor.target_source_scroll);
            }
        };
        if (editor.target_source_selected < 0 && editor.target_row > 9) {
            editor.target_row = 9;
        }
        if (event.key == platform::key::Up) {
            if (editor.target_row <= 10) {
                editor.target_row = std::max(0, editor.target_row - 1);
                if (editor.target_row < 10) {
                    editor.target_source_selected = -1;
                }
            } else if (editor.target_source_selected > 0) {
                --editor.target_source_selected;
                clamp_target_source_state();
                sync_target_source_row();
            }
            return true;
        }
        if (event.key == platform::key::Down) {
            if (editor.target_row < 9) {
                ++editor.target_row;
                return true;
            }
            if (editor.target_row == 9) {
                if (source_count == 0) {
                    return true;
                }
                if (editor.target_source_selected < 0) {
                    editor.target_source_selected =
                        editor.target_source_scroll;
                }
                clamp_target_source_state();
                sync_target_source_row();
                return true;
            }
            if (editor.target_source_selected < source_count - 1) {
                ++editor.target_source_selected;
            }
            clamp_target_source_state();
            sync_target_source_row();
            return true;
        }
        const auto activate_target_source = [&]() {
            if (editor.target_source_selected < 0) {
                return;
            }
            const std::vector<TargetSourceRow> entries =
                editor_target_source_entries();
            if (editor.target_source_selected >=
                static_cast<int>(entries.size())) {
                return;
            }
            const TargetSourceRow& entry =
                entries[static_cast<std::size_t>(
                    editor.target_source_selected)];
            if (entry.kind == TargetSourceRow::Kind::Exclude) {
                project_editor_target_include_source();
            } else if (entry.kind == TargetSourceRow::Kind::Effective &&
                       entry.from_shared) {
                project_editor_target_exclude_source();
            }
            clamp_target_source_state();
            sync_target_source_row();
        };
        if (event.key == platform::key::Enter) {
            if (editor.target_row >= 3 && editor.target_row < 10 &&
                has_profile) {
                const int field = editor.target_row - 3;
                if (field == static_cast<int>(TargetField::FarCalls)) {
                    project::TargetProfile* profile = editor_profile();
                    if (profile != nullptr) {
                        profile->far_calls = !profile->far_calls;
                    }
                    project_editor_validate();
                    recompute_layout();
                } else {
                    project_editor_begin_edit(field);
                }
            } else if (editor.target_row < 3) {
                project_editor_toggle_target(editor.target_row);
            } else {
                activate_target_source();
            }
            return true;
        }
        if (event_character(event) == ' ') {
            if (editor.target_row < 3) {
                project_editor_toggle_target(editor.target_row);
            } else if (editor.target_row < 10 && has_profile &&
                       editor.target_row - 3 ==
                           static_cast<int>(TargetField::FarCalls)) {
                project::TargetProfile* profile = editor_profile();
                if (profile != nullptr) {
                    profile->far_calls = !profile->far_calls;
                }
                project_editor_validate();
                recompute_layout();
            } else if (editor.target_row >= 10) {
                activate_target_source();
            }
            return true;
        }
        return true;
    }
    if (editor.tab == 3) {
        const int rows = static_cast<int>(LibraryRow::LinkOrder) + 1;
        if (event.key == platform::key::Up) {
            editor.library_row = std::max(0, editor.library_row - 1);
            return true;
        }
        if (event.key == platform::key::Down) {
            editor.library_row = std::min(rows - 1, editor.library_row + 1);
            return true;
        }
        if (editor_profile() == nullptr) {
            return true;
        }
        if (event.key == platform::key::Enter) {
            switch (static_cast<LibraryRow>(editor.library_row)) {
            case LibraryRow::Target:
                project_editor_next_library_target();
                return true;
            case LibraryRow::RuntimeMode:
            case LibraryRow::LibrariesMode:
                project_editor_toggle_library_mode(editor.library_row);
                return true;
            case LibraryRow::RuntimeUnits:
            case LibraryRow::LibraryObjects:
                project_editor_begin_edit(editor.library_row);
                return true;
            default:
                return true;
            }
        }
        if (event_character(event) == ' ' &&
            (editor.library_row == static_cast<int>(LibraryRow::RuntimeMode) ||
             editor.library_row ==
                 static_cast<int>(LibraryRow::LibrariesMode))) {
            project_editor_toggle_library_mode(editor.library_row);
            return true;
        }
        return true;
    }
    if (editor.tab == 4 && event.key == platform::key::Enter) {
        project_editor_run_build(false, true);
        return true;
    }
    return true;
}

void DebuggerSurface::Impl::draw_project_editor(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect card = layout.project_editor_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kBorder);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);

    const int left = card.x + 28;
    const int inner = card.width - 56;
    const std::string name =
        project::resolve_name(editor.draft, editor.location.root);
    canvas.text(left, card.y + 14, "PROJECT", ui::theme::kText,
                FontRole::UiBold, 2);
    canvas.text(left + Canvas::text_width("PROJECT", FontRole::UiBold) * 2 + 20,
                card.y + 20, clip(name, inner - 300, FontRole::UiBold),
                ui::theme::kText, FontRole::UiBold);
    if (project_editor_dirty()) {
        canvas.text(card.x + card.width - 28 -
                        Canvas::text_width("UNSAVED CHANGES", FontRole::MonoSmall),
                    card.y + 24, "UNSAVED CHANGES", ui::theme::kBad,
                    FontRole::MonoSmall);
    } else {
        canvas.text(card.x + card.width - 28 -
                        Canvas::text_width("SAVED", FontRole::MonoSmall),
                    card.y + 24, "SAVED", ui::theme::kDim, FontRole::MonoSmall);
    }
    canvas.text(left, card.y + 44,
                clip("Root: " + display_folder(editor.location.root) +
                         "   [read-only]",
                     inner, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    const std::string file =
        editor.location.file.empty()
            ? std::string(project::kProjectFileName)
            : std::filesystem::path(host_path(editor.location.file))
                  .filename()
                  .generic_string();
    canvas.text(left, card.y + 60,
                "File: " + file + "   Target: " +
                    (editor_target_id().empty() ? "(none)"
                                                : editor_target_id()),
                ui::theme::kDim, FontRole::MonoSmall);
    canvas.fill(Rect{left, card.y + 74, inner, 1}, ui::theme::kBorder);

    // The tab strip.
    const std::array<std::string_view, 5> tab_labels{
        "GENERAL", "SOURCES", "TARGETS", "LIBRARIES", "BUILD"};
    for (std::size_t index = 0; index < tab_labels.size(); ++index) {
        const bool active = editor.tab == static_cast<int>(index);
        const Rect& tab = layout.project_editor_tabs[index];
        canvas.fill(tab, active ? ui::theme::kPanelAlt : ui::theme::kPanel);
        canvas.frame(tab, active ? ui::theme::kAccent : ui::theme::kBorder);
        canvas.text(tab.x + 8, tab.y + 6, tab_labels[index],
                    active ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    canvas.fill(Rect{left, card.y + 104, inner, 1}, ui::theme::kBorder);

    // The active tab's rows are drawn uniformly; the tab-specific action strips
    // and section labels are drawn around them.
    const std::vector<std::string> rows = editor_rows();
    if (editor.tab == 1) {
        draw_chooser_button(canvas, layout.project_editor_add_files, "ADD FILES",
                            false);
        draw_chooser_button(canvas, layout.project_editor_add_folder,
                            "ADD FOLDER", false);
        draw_chooser_button(canvas, layout.project_editor_remove, "REMOVE",
                            false);
        draw_chooser_button(canvas, layout.project_editor_move_up, "MOVE UP",
                            false);
        draw_chooser_button(canvas, layout.project_editor_move_down, "MOVE DOWN",
                            false);
        if (rows.empty()) {
            canvas.text(left, card.y + 154, "(no sources; use ADD FILES)",
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    if (editor.tab == 2) {
        const std::string selected = editor_target_id();
        if (!selected.empty()) {
            canvas.text(left, card.y + 196,
                        "OVERRIDES  " + selected +
                            "   (click a target row to switch)",
                        ui::theme::kAccent, FontRole::MonoSmall);
            // The per-target source-override section. Its rows follow the
            // profile rows and are limited to the window that fits; the label
            // carries the group counts and the visible range so a long list is
            // still navigable.
            const std::vector<TargetSourceRow> entries =
                editor_target_source_entries();
            int additions = 0;
            int exclusions = 0;
            for (const TargetSourceRow& entry : entries) {
                if (entry.kind == TargetSourceRow::Kind::Add) {
                    ++additions;
                } else if (entry.kind == TargetSourceRow::Kind::Exclude) {
                    ++exclusions;
                }
            }
            const int total = static_cast<int>(entries.size());
            const int effective = total - additions - exclusions;
            const int visible = target_source_visible_rows();
            const int first = std::clamp(
                editor.target_source_scroll, 0, std::max(0, total - visible));
            std::string label = "TARGET SOURCES  " + selected +
                                "   additions: " + std::to_string(additions) +
                                "   excluded: " + std::to_string(exclusions) +
                                "   effective: " + std::to_string(effective);
            if (visible < total) {
                label += "   showing " + std::to_string(first + 1) + "-" +
                         std::to_string(first + visible) + " of " +
                         std::to_string(total);
            }
            canvas.text(left, card.y + 376,
                        clip(label, inner, FontRole::MonoSmall),
                        ui::theme::kAccent, FontRole::MonoSmall);
            draw_chooser_button(canvas,
                                layout.project_editor_target_add_file,
                                "ADD FILE", false);
            draw_chooser_button(canvas,
                                layout.project_editor_target_add_folder,
                                "ADD FOLDER", false);
            draw_chooser_button(canvas, layout.project_editor_target_remove,
                                "REMOVE", false);
            draw_chooser_button(canvas, layout.project_editor_target_move_up,
                                "MOVE UP", false);
            draw_chooser_button(canvas, layout.project_editor_target_move_down,
                                "MOVE DOWN", false);
            draw_chooser_button(canvas, layout.project_editor_target_exclude,
                                "EXCLUDE", false);
            draw_chooser_button(canvas, layout.project_editor_target_include,
                                "INCLUDE", false);
        } else {
            canvas.text(left, card.y + 196,
                        "OVERRIDES  (enable a target to edit its profile)",
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    if (editor.tab == 3) {
        canvas.text(left, card.y + 108,
                    "RUNTIME AND LIBRARIES   (per target; list order is link "
                    "order)",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    if (editor.tab == 4) {
        const auto active = [this](ProjectEditorState::BuildAction action) {
            return editor.build_running && editor.build_action == action;
        };
        draw_chooser_button(canvas, layout.project_editor_build, "BUILD", false,
                            active(ProjectEditorState::BuildAction::Build));
        draw_chooser_button(canvas, layout.project_editor_build_all,
                            "BUILD ALL", false,
                            active(ProjectEditorState::BuildAction::BuildAll));
        draw_chooser_button(canvas, layout.project_editor_clean, "CLEAN", false,
                            active(ProjectEditorState::BuildAction::Clean));
        if (!layout.project_editor_external.empty()) {
            draw_chooser_button(
                canvas, layout.project_editor_external, "EXTERNAL BUILD", false,
                active(ProjectEditorState::BuildAction::External));
        }
        if (!layout.project_editor_log_button.empty()) {
            draw_chooser_button(canvas, layout.project_editor_log_button, "LOG",
                                false);
        }
        const std::string status =
            editor.build_status.empty() ? "not built yet" : editor.build_status;
        canvas.text(left + 400, card.y + 118,
                    clip(status, inner - 400, FontRole::MonoSmall),
                    editor.build_status.empty() ? ui::theme::kDim
                                                : ui::theme::kText,
                    FontRole::MonoSmall);
        // The external command is displayed here without ever running it. The
        // resolved argv comes from the host on entering the tab; a project
        // without one draws the "none" line in the dim style.
        std::string external_line;
        bool external_bad = false;
        if (!editor.external_error.empty()) {
            external_line = "external: " + editor.external_error;
            external_bad = true;
        } else if (editor.external.available) {
            external_line = "external: ";
            for (std::size_t index = 0; index < editor.external.argv.size();
                 ++index) {
                if (index != 0) {
                    external_line += " ";
                }
                external_line += editor.external.argv[index];
            }
            if (!editor.external.image.empty()) {
                external_line += "  ->  " + editor.external.image;
            }
            external_line += editor.external.confirmed
                                 ? "   [trusted this session]"
                                 : "   [not trusted yet]";
        } else if (editor.draft.build.has_value()) {
            external_line = "external: (the command could not be resolved)";
            external_bad = true;
        } else {
            external_line = "external: (none; this project builds natively)";
        }
        canvas.text(left, card.y + 146,
                    clip(external_line, inner, FontRole::MonoSmall),
                    external_bad ? ui::theme::kBad : ui::theme::kDim,
                    FontRole::MonoSmall);
        if (rows.empty()) {
            canvas.text(left, card.y + 190,
                        "(no build or clean result yet)", ui::theme::kDim,
                        FontRole::MonoSmall);
        }
    }
    for (int index = 0; index < layout.project_editor_row_count; ++index) {
        const Rect row =
            layout.project_editor_rows[static_cast<std::size_t>(index)];
        const bool selected =
            (editor.tab == 1 && editor.source_selected == index) ||
            (editor.tab == 2 && editor.target_row == index) ||
            (editor.tab == 3 && editor.library_row == index);
        if (selected) {
            canvas.fill(row, ui::theme::kPanelAlt);
        }
        const bool editing_row =
            editor.editing &&
            ((editor.tab == 0 && editor.edit_field == index) ||
             (editor.tab == 2 && editor.target_row == index &&
              index >= 3 && editor.edit_field == index - 3) ||
             (editor.tab == 3 && editor.edit_field == index));
        if (editing_row) {
            canvas.frame(row, ui::theme::kAccent);
        }
        const std::string& text = rows[static_cast<std::size_t>(index)];
        const bool primary = editor.tab != 2 || index < 3;
        Color color = primary ? ui::theme::kText : ui::theme::kStats;
        if (editor.tab == 2 && index >= 10) {
            // The source-override rows carry their own notes; a conflict the
            // shared model would reject is red, a stale exclusion the build
            // ignores is dim.
            if (text.find("conflict:") != std::string::npos) {
                color = ui::theme::kBad;
            } else if (text.find("not a shared source") != std::string::npos) {
                color = ui::theme::kDim;
            }
        }
        canvas.text(row.x + 6, row.y + 3, clip(text, row.width - 12,
                                               FontRole::MonoSmall),
                    color, FontRole::MonoSmall);
    }

    if (!editor.error.empty()) {
        canvas.text(left, layout.project_editor_save.y - 24,
                    clip("error: " + editor.error, inner, FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    } else if (!editor.build_error.empty()) {
        canvas.text(left, layout.project_editor_save.y - 24,
                    clip("build: " + editor.build_error, inner,
                         FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    } else {
        canvas.text(left, layout.project_editor_save.y - 24,
                    "Tab: next tab.  Enter: edit.  Esc: close (asks to save).",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.project_editor_cancel, "CANCEL", false);
    draw_chooser_button(canvas, layout.project_editor_debug, "DEBUG", false);
    draw_chooser_button(canvas, layout.project_editor_save_as, "SAVE AS",
                        false);
    draw_chooser_button(canvas, layout.project_editor_save, "SAVE", false);
}

void DebuggerSurface::Impl::draw_project_editor_log(Canvas& canvas) {
    if (!editor.build_log_open) {
        return;
    }
    const Rect card = layout.project_editor_log_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 20;
    canvas.text(left, card.y + 14, "BUILD LOG", ui::theme::kText,
                FontRole::UiBold);
    canvas.text(left + Canvas::text_width("BUILD LOG", FontRole::UiBold) + 16,
                card.y + 17, "read-only; Ctrl+C copies all", ui::theme::kDim,
                FontRole::MonoSmall);

    const Rect content = layout.project_editor_log_content;
    canvas.fill(content, ui::theme::kBackground);
    canvas.frame(content, ui::theme::kBorder);
    const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
    const int visible_lines = std::max(1, content.height / line_step);
    const std::vector<std::string> lines =
        wrap_log_lines(editor.build_log, content.width - 16,
                       FontRole::MonoSmall);
    const int max_scroll = std::max(
        0, static_cast<int>(lines.size()) - visible_lines);
    editor.build_log_scroll =
        std::clamp(editor.build_log_scroll, 0, max_scroll);
    const int first = editor.build_log_scroll;
    const int last =
        std::min(static_cast<int>(lines.size()), first + visible_lines);
    for (int index = first; index < last; ++index) {
        const int y = content.y + 6 + (index - first) * line_step;
        canvas.text(content.x + 8, y,
                    lines[static_cast<std::size_t>(index)], ui::theme::kText,
                    FontRole::MonoSmall);
    }
    if (max_scroll > 0) {
        const int track_x = content.x + content.width - 8;
        const int track_height = content.height - 8;
        const int thumb_height = std::max(
            18, track_height * visible_lines /
                    static_cast<int>(lines.size()));
        const int thumb_y =
            content.y + 4 +
            (track_height - thumb_height) * first / std::max(1, max_scroll);
        canvas.fill(Rect{track_x, content.y + 4, 3, track_height},
                    ui::theme::kBorder);
        canvas.fill(Rect{track_x, thumb_y, 3, thumb_height},
                    ui::theme::kAccent);
    }
    canvas.text(left, card.y + card.height - 62,
                "PageUp/PageDown or Up/Down scrolls. COPY puts the complete log "
                "on the clipboard.",
                ui::theme::kDim, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_editor_log_close, "CLOSE",
                        false);
    draw_chooser_button(canvas, layout.project_editor_log_copy, "COPY",
                        false);
}

void DebuggerSurface::Impl::draw_project_editor_external(Canvas& canvas) {
    if (!editor.external_confirm) {
        return;
    }
    const Rect card = layout.project_editor_external_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kBad);
    canvas.text(card.x + 24, card.y + 20, "RUN EXTERNAL BUILD COMMAND?",
                ui::theme::kText, FontRole::UiBold);
    canvas.text(card.x + 24, card.y + 46,
                clip("This argv comes from the project file and runs as arbitrary "
                     "code.",
                     card.width - 48, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    canvas.text(card.x + 24, card.y + 66, "argv (no shell):", ui::theme::kAccent,
                FontRole::MonoSmall);
    constexpr int kMaxArgvLines = 4;
    int y = card.y + 88;
    for (std::size_t index = 0; index < editor.external.argv.size(); ++index) {
        if (index == static_cast<std::size_t>(kMaxArgvLines)) {
            canvas.text(card.x + 24, y,
                        "... (+" +
                            std::to_string(editor.external.argv.size() -
                                           kMaxArgvLines) +
                            " more)",
                        ui::theme::kDim, FontRole::MonoSmall);
            break;
        }
        canvas.text(card.x + 24, y,
                    clip("  " + editor.external.argv[index], card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        y += 18;
    }
    if (!editor.external.image.empty()) {
        canvas.text(card.x + 24, card.y + 172,
                    clip("image: " + editor.external.image, card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
    }
    canvas.text(card.x + 24, card.y + 192,
                "TRUST & RUN records the trust and executes the command; "
                "CANCEL runs nothing.",
                ui::theme::kBad, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_editor_external_trust, "TRUST & RUN",
                        editor.external_focus == 0);
    draw_chooser_button(canvas, layout.project_editor_external_cancel, "CANCEL",
                        editor.external_focus == 1);
}

void DebuggerSurface::Impl::draw_project_editor_confirm(Canvas& canvas) {
    if (!editor.confirm) {
        return;
    }
    const Rect card = layout.project_editor_confirm_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.text(card.x + 24, card.y + 20, "UNSAVED PROJECT CHANGES",
                ui::theme::kText, FontRole::UiBold);
    canvas.text(card.x + 24, card.y + 50,
                "Save your changes before closing the project manager?",
                ui::theme::kDim, FontRole::MonoSmall);
    const std::string detail =
        "dirty fields: " + project::resolve_name(editor.draft,
                                                 editor.location.root);
    canvas.text(card.x + 24, card.y + 70, clip(detail, card.width - 48,
                                               FontRole::MonoSmall),
                ui::theme::kStats, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_editor_confirm_save, "SAVE",
                        editor.confirm_focus == 0);
    draw_chooser_button(canvas, layout.project_editor_confirm_discard,
                        "DISCARD", editor.confirm_focus == 1);
    draw_chooser_button(canvas, layout.project_editor_confirm_cancel, "CANCEL",
                        editor.confirm_focus == 2);
}

void DebuggerSurface::Impl::draw_scrollbar(Canvas& canvas, SurfacePanel panel) {
    // Every caller refreshed the panel's scroll geometry for this frame before
    // asking for the scrollbar, so the bar draws from that state instead of
    // rebuilding the panel's row content a second time.
    const ScrollState& state = scroll_state(panel);
    if (state.content <= state.visible || state.track.empty()) {
        return;
    }
    canvas.fill(state.track, ui::theme::kPanelAlt);
    canvas.fill(state.thumb, focus == panel ? ui::theme::kAccent : ui::theme::kDim);
}

void DebuggerSurface::Impl::draw_panel(Canvas& canvas, Rect rect,
                                       std::string_view title,
                                       std::string_view right_label,
                                       const std::vector<std::string>& lines,
                                       SurfacePanel panel) {
    if (rect.empty()) {
        return;
    }
    // The caller built `lines` for this frame already, so the row count comes
    // from that list instead of rebuilding it through panel_rows().
    update_scroll(panel, static_cast<int>(lines.size()));
    const ScrollState& state = scroll_state(panel);
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == panel && panel != SurfacePanel::None
                     ? ui::theme::kAccent
                     : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, title, ui::theme::kAccent,
                FontRole::UiBold);
    if (!right_label.empty()) {
        const int label_width = Canvas::text_width(right_label, FontRole::MonoSmall);
        if (label_width + 16 <
            rect.width - Canvas::text_width(title, FontRole::UiBold)) {
            canvas.text(rect.x + rect.width - label_width - 8, rect.y + 6,
                        right_label, ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    const bool scrollbar = state.content > state.visible;
    const int text_width = rect.width - 16 - (scrollbar ? 8 : 0);
    int y = rect.y + ui::theme::kPanelHeaderHeight + 8;
    for (std::size_t index = static_cast<std::size_t>(state.offset);
         index < lines.size() && y + row_height() <= rect.y + rect.height; ++index) {
        canvas.text(rect.x + 8, y,
                    clip(lines[index], text_width, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
        y += row_height();
    }
    if (scrollbar) {
        draw_scrollbar(canvas, panel);
    }
}

void DebuggerSurface::Impl::draw_source_panel(Canvas& canvas) {
    const Rect rect = layout.source;
    if (rect.empty()) {
        return;
    }
    update_scroll(SurfacePanel::Source);
    const LineInfo* current_line = session->line_at(session->pc());
    const SourceFile* source = current_source();
    ScrollState& state = scroll_state(SurfacePanel::Source);
    // Follow the PC while the pane is not pinned and the user has not scrolled
    // it; a manual scroll suspends this until the next step or run (M7.22).
    if (!source_state.pinned && current_line != nullptr && source != nullptr &&
        current_line->source == source->id && state.autoscroll) {
        const int visible_rows = std::max(
            1, (rect.height - ui::theme::kPanelHeaderHeight - 4) / row_height());
        const int line_index = static_cast<int>(current_line->line) - 1;
        // Keep the highlight between the top 20% and bottom 80% of the pane;
        // once it leaves that band, scroll so it sits at about 50% again.
        const int band_low = state.offset + visible_rows * 2 / 10;
        const int band_high = state.offset + visible_rows * 8 / 10;
        if (line_index < band_low || line_index >= band_high) {
            state.offset = line_index - visible_rows / 2;
        }
        state.offset = ui::clamp_scroll(state.offset, state.content, state.visible);
    }
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Source ? ui::theme::kAccent
                                               : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "SOURCE", ui::theme::kAccent,
                FontRole::UiBold);

    const std::string name =
        current_source() != nullptr ? current_source()->name : "(no source)";
    canvas.fill(layout.source_dropdown, ui::theme::kPanel);
    canvas.frame(layout.source_dropdown, ui::theme::kBorder);
    canvas.text(layout.source_dropdown.x + 4, layout.source_dropdown.y + 3,
                clip(name + " v", layout.source_dropdown.width - 8,
                     FontRole::MonoSmall),
                ui::theme::kText, FontRole::MonoSmall);
    draw_small_button(canvas, layout.source_pin, "PIN",
                      source_state.pinned ? ui::theme::kAccent : ui::theme::kDim,
                      source_state.pinned ? ui::theme::kAccent : ui::theme::kBorder);
    draw_small_button(canvas, layout.source_over, "OVER", ui::theme::kText,
                      ui::theme::kBorder);
    draw_small_button(canvas, layout.source_in, "IN", ui::theme::kText,
                      ui::theme::kBorder);
    draw_small_button(canvas, layout.source_out, "OUT", ui::theme::kText,
                      ui::theme::kBorder);

    const bool scrollbar = state.content > state.visible;
    const int text_width = rect.width - 60 - (scrollbar ? 8 : 0);
    int y = rect.y + ui::theme::kPanelHeaderHeight + 4;
    for (std::size_t index = static_cast<std::size_t>(state.offset);
         index < source_state.text.size() &&
         y + row_height() <= rect.y + rect.height; ++index) {
        const int line_number = static_cast<int>(index) + 1;
        const bool current = current_line != nullptr && source != nullptr &&
                             current_line->source == source->id &&
                             static_cast<int>(current_line->line) == line_number;
        if (current) {
            canvas.fill(Rect{rect.x + 1, y, rect.width - 2, row_height()},
                        ui::theme::kPanelAlt);
            canvas.fill(Rect{rect.x + 1, y, 2, row_height()}, ui::theme::kAccent);
        }
        bool has_breakpoint = false;
        bool unresolved = false;
        if (source != nullptr) {
            for (const BreakpointView& breakpoint : session->breakpoints()) {
                if (breakpoint.has_line && breakpoint.file == source->path &&
                    breakpoint.line == line_number) {
                    has_breakpoint = true;
                    unresolved = !line_breakpoint_resolved(breakpoint);
                    break;
                }
            }
        }
        const Rect square{rect.x + 4, y + 4, 8, 8};
        if (has_breakpoint) {
            if (unresolved) {
                // A line with no executable address is marked, not lit: the
                // breakpoint exists but can never fire (M7.23).
                canvas.frame(square, ui::theme::kDim);
            } else {
                canvas.fill(square, ui::theme::kBad);
            }
        } else {
            canvas.frame(square, ui::theme::kBorder);
        }
        const std::string number = std::to_string(line_number);
        canvas.text(rect.x + 50 - Canvas::text_width(number, FontRole::MonoSmall), y,
                    number, current ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(rect.x + 60, y,
                    clip(source_state.text[index], text_width, FontRole::MonoSmall),
                    current ? ui::theme::kText : ui::theme::kDim, FontRole::MonoSmall);
        y += row_height();
    }
    if (scrollbar) {
        draw_scrollbar(canvas, SurfacePanel::Source);
    }
}

void DebuggerSurface::Impl::draw_disassembly_panel(Canvas& canvas) {
    const Rect rect = layout.disassembly;
    if (rect.empty()) {
        return;
    }
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Disassembly ? ui::theme::kAccent
                                                    : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "DISASSEMBLY", ui::theme::kText,
                FontRole::UiBold);
    draw_small_button(canvas, layout.disassembly_over, "OVER", ui::theme::kText,
                      ui::theme::kBorder);
    draw_small_button(canvas, layout.disassembly_in, "IN", ui::theme::kText,
                      ui::theme::kBorder);
    draw_small_button(canvas, layout.disassembly_out, "OUT", ui::theme::kText,
                      ui::theme::kBorder);

    if (!program.loaded) {
        disasm_entries.clear();
        disasm_rows.clear();
        canvas.text(rect.x + 8, rect.y + 32, "(no disassembly)", ui::theme::kDim,
                    FontRole::MonoSmall);
        return;
    }
    refresh_disassembly();
    update_scroll(SurfacePanel::Disassembly);
    ScrollState& scroll = scroll_state(SurfacePanel::Disassembly);
    const TargetLayout& target = session->layout();
    const std::uint64_t pc = session->pc();
    // Follow the PC, but never let it enter the top or bottom fifth of the
    // viewport while following: a step scrolls the smallest amount that puts
    // the current instruction back inside [20%, 80%].
    if (scroll.autoscroll && !disasm_entries.empty()) {
        int pc_row = -1;
        for (std::size_t index = 0; index < disasm_entries.size(); ++index) {
            if (disasm_entries[index].address == pc) {
                pc_row = static_cast<int>(index);
                break;
            }
        }
        if (pc_row >= 0) {
            const int margin = std::max(1, scroll.visible / 5);
            const int low = margin;
            const int high = std::max(low + 1, scroll.visible - margin);
            int offset = scroll.offset;
            if (pc_row < offset + low) {
                offset = pc_row - low;
            } else if (pc_row >= offset + high) {
                offset = pc_row - high + 1;
            }
            if (offset != scroll.offset) {
                scroll.offset = ui::clamp_scroll(offset, scroll.content,
                                                 scroll.visible);
                update_scroll(SurfacePanel::Disassembly);
            }
        }
    }

    // Reserve byte columns for the widest instruction in the listing. A row with
    // an extension word needs eight bytes; clipping the strip to the fixed width
    // of a four-byte instruction hid the literal and made the row look wrong.
    int max_bytes = 4;
    for (const DisasmEntry& entry : disasm_entries) {
        if (entry.valid) {
            max_bytes = std::max(
                max_bytes, std::min(8, static_cast<int>(entry.instruction.length)));
        }
    }
    // Extended instructions need two 32-bit groups; grouping keeps all eight
    // bytes visible while leaving room for the mnemonic in a narrow pane.
    const bool grouped = max_bytes > 4;
    const std::string byte_field =
        grouped ? "00000000 00000000" : "00 00 00 00 ";
    const int byte_x = rect.x + 104;
    const int mnemonic_x =
        byte_x + Canvas::text_width(byte_field, FontRole::MonoSmall) + 8;
    int max_instruction_width = 0;
    for (const DisasmEntry& entry : disasm_entries) {
        if (!entry.valid) {
            continue;
        }
        max_instruction_width = std::max(
            max_instruction_width,
            Canvas::text_width(entry.instruction.mnemonic + " " +
                                   entry.instruction.operands,
                               FontRole::MonoSmall));
    }
    const int comment_space = 96;
    const int comment_x =
        mnemonic_x +
        std::max(40, std::min(max_instruction_width + 12,
                              std::max(40, rect.x + rect.width - mnemonic_x -
                                               comment_space - 8)));

    int y = rect.y + ui::theme::kPanelHeaderHeight + 4;
    for (int viewport_row = 0; viewport_row < scroll.visible; ++viewport_row) {
        const std::size_t index = static_cast<std::size_t>(scroll.offset) +
                                  static_cast<std::size_t>(viewport_row);
        if (index >= disasm_entries.size()) {
            break;
        }
        const DisasmEntry& entry = disasm_entries[index];
        const std::uint64_t address = entry.address;
        const InstructionView& instruction = entry.instruction;
        const bool valid = entry.valid;
        const bool current = address == pc;
        if (current) {
            canvas.fill(Rect{rect.x + 1, y, rect.width - 2, row_height()},
                        ui::theme::kPanelAlt);
            canvas.fill(Rect{rect.x + 1, y, 2, row_height()}, ui::theme::kAccent);
        }
        bool has_breakpoint = false;
        for (const BreakpointView& breakpoint : session->breakpoints()) {
            if (!breakpoint.has_line && breakpoint.address == address) {
                has_breakpoint = true;
                break;
            }
        }
        const Rect square{rect.x + 4, y + 4, 8, 8};
        if (has_breakpoint) {
            canvas.fill(square, ui::theme::kBad);
        } else {
            canvas.frame(square, ui::theme::kBorder);
        }
        canvas.text(rect.x + 20, y, hex_value(address, target.address_bits),
                    current ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
        std::string bytes;
        if (valid) {
            // A variable-width target can have a one- or two-byte instruction. Print
            // exactly the bytes the decoder consumed; padding the field below keeps
            // the mnemonic column aligned without borrowing bytes from the next row.
            const unsigned count =
                std::min<unsigned>(8, std::max<unsigned>(1, instruction.length));
            const bool row_grouped = grouped && instruction.length > 4;
            for (unsigned byte_index = 0; byte_index < count; ++byte_index) {
                char buffer[4] = {};
                std::snprintf(buffer, sizeof(buffer), "%02X",
                              static_cast<unsigned>(
                                  instruction.bytes[byte_index]));
                bytes += buffer;
                if (row_grouped) {
                    if ((byte_index + 1) % 4 == 0 && byte_index + 1 < count) {
                        bytes += ' ';
                    }
                } else {
                    bytes += ' ';
                }
            }
            const std::size_t field_width =
                static_cast<std::size_t>(grouped ? 17 : 11);
            if (bytes.size() < field_width) {
                bytes.append(field_width - bytes.size(), ' ');
            }
        } else {
            bytes = grouped ? "???????? ????????" : "?? ?? ?? ?? ";
        }
        canvas.text(byte_x, y, bytes, ui::theme::kDim, FontRole::MonoSmall);
        const std::string text =
            valid ? instruction.mnemonic + " " + instruction.operands
                  : "(no code)";
        canvas.text(mnemonic_x, y,
                    clip(text, std::max(0, (instruction.comment.empty()
                                               ? rect.x + rect.width - mnemonic_x - 8
                                               : comment_x - mnemonic_x - 8)),
                         FontRole::MonoSmall),
                    current ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
        if (!instruction.comment.empty()) {
            const int comment_width = rect.x + rect.width - comment_x - 8;
            if (comment_width > 0) {
                canvas.text(comment_x, y,
                            clip("; " + instruction.comment, comment_width,
                                 FontRole::MonoSmall),
                            ui::theme::kDim, FontRole::MonoSmall);
            }
        }
        y += row_height();
    }
    if (scroll.content > scroll.visible) {
        draw_scrollbar(canvas, SurfacePanel::Disassembly);
    }
}

void DebuggerSurface::Impl::draw_source_menu(Canvas& canvas) {
    if (!source_state.menu) {
        return;
    }
    canvas.fill(source_state.menu_rect, ui::theme::kPanel);
    canvas.frame(source_state.menu_rect, ui::theme::kAccent);
    int y = source_state.menu_rect.y + 4;
    const std::vector<SourceFile>& sources = session->info().sources;
    for (std::size_t index = 0; index < sources.size(); ++index) {
        if (y + 16 > source_state.menu_rect.y + source_state.menu_rect.height) {
            break;
        }
        const bool current = static_cast<int>(index) == source_state.index;
        canvas.text(source_state.menu_rect.x + 8, y,
                    clip_left(host_path(sources[index].path),
                              source_state.menu_rect.width - 16,
                              FontRole::MonoSmall),
                    current ? ui::theme::kAccent : ui::theme::kText,
                    FontRole::MonoSmall);
        y += 16;
    }
}

void DebuggerSurface::Impl::draw_memory_panel(Canvas& canvas) {
    const Rect rect = layout.memory;
    if (rect.empty()) {
        return;
    }
    // The body rows are needed for the scroll size and the draw; build them once.
    const std::vector<std::string> body_rows =
        memory_map_view ? memory_map_lines() : memory_lines();
    update_scroll(SurfacePanel::Memory, static_cast<int>(body_rows.size()));
    const ScrollState& state = scroll_state(SurfacePanel::Memory);
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Memory ? ui::theme::kAccent
                                               : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "MEMORY", ui::theme::kAccent,
                FontRole::UiBold);
    // The address editor belongs to the hexadecimal dump; the MAP view has no
    // single start address to edit.
    if (!memory_map_view) {
        canvas.fill(layout.memory_address, ui::theme::kPanel);
        canvas.frame(layout.memory_address, ui::theme::kBorder);
        const std::string address_text =
            editing && focus == SurfacePanel::Memory
                ? edit_buffer + "_"
                : hex_value(memory_base, 32);
        canvas.text(layout.memory_address.x + 6, layout.memory_address.y + 3,
                    address_text, ui::theme::kText, FontRole::MonoSmall);
    }
    // The switch's label names the view it opens, so the button is its own
    // affordance: MAP while the dump is shown, HEX while the map is shown.
    draw_small_button(canvas, layout.memory_map_toggle,
                      memory_map_view ? "HEX" : "MAP",
                      memory_map_view ? ui::theme::kAccent : ui::theme::kText,
                      focus == SurfacePanel::Memory ? ui::theme::kAccent
                                                    : ui::theme::kBorder);

    int y = rect.y + ui::theme::kPanelHeaderHeight + 4;
    if (memory_map_view) {
        const std::vector<std::string>& rows = body_rows;
        for (std::size_t index = static_cast<std::size_t>(state.offset);
             index < rows.size() && y + row_height() <= rect.y + rect.height;
             ++index) {
            canvas.text(rect.x + 8, y,
                        clip(rows[index], rect.width - 16, FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
            y += row_height();
        }
    } else {
        const std::vector<std::string>& lines = body_rows;
        for (std::size_t index = static_cast<std::size_t>(state.offset);
             index < lines.size() && y + 20 <= rect.y + rect.height; ++index) {
            if (memory_edit_byte != static_cast<std::uint64_t>(-1)) {
                const std::uint64_t row_base =
                    memory_base + static_cast<std::uint64_t>(index) * 8U;
                const int byte_x = rect.x + 8 + memory_byte_prefix_width();
                const int byte_width = memory_byte_cell_width();
                for (int column = 0; column < 8; ++column) {
                    if (row_base + static_cast<std::uint64_t>(column) ==
                        memory_edit_byte) {
                        canvas.fill(Rect{byte_x + column * byte_width, y,
                                         byte_width, 19},
                                    ui::theme::kPanelAlt);
                        canvas.frame(Rect{byte_x + column * byte_width, y,
                                          byte_width, 19},
                                     ui::theme::kAccent);
                    }
                }
            }
            canvas.text(rect.x + 8, y + 2,
                        clip(lines[index], rect.width - 16, FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
            y += 20;
        }
    }
    if (state.content > state.visible) {
        draw_scrollbar(canvas, SurfacePanel::Memory);
    }
}

void DebuggerSurface::Impl::draw_variables_panel(Canvas& canvas) {
    const Rect rect = layout.variables;
    if (rect.empty()) {
        return;
    }
    const std::vector<VarRow> rows = variable_rows();
    update_scroll(SurfacePanel::Variables, static_cast<int>(rows.size()));
    const ScrollState& state = scroll_state(SurfacePanel::Variables);
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Variables ? ui::theme::kAccent
                                                  : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "VARIABLES", ui::theme::kAccent,
                FontRole::UiBold);
    const bool scrollbar = state.content > state.visible;
    const int text_width = rect.width - 16 - (scrollbar ? 8 : 0);
    for (const VarRow& row : rows) {
        const int y = row.rect.y - state.offset * row_height();
        if (y < rect.y + ui::theme::kPanelHeaderHeight + 4 ||
            y + row_height() > rect.y + rect.height) {
            continue;
        }
        if (!row.header && row.key == selected_variable) {
            canvas.fill(Rect{rect.x + 1, y, rect.width - 2, row_height()},
                        ui::theme::kPanelAlt);
        }
        const int marker_x = rect.x + 8 + row.depth * 12;
        if (!row.header && row.expandable) {
            const std::string& type =
                row.has_member ? row.member.type_name : row.variable.type_name;
            const bool pointer =
                !type.empty() && type.back() == '*';
            canvas.text(marker_x, y,
                        pointer ? "->" : (row.expanded ? "-" : "+"),
                        ui::theme::kAccent, FontRole::MonoSmall);
        }
        canvas.text(marker_x + 10, y,
                    clip(row.text, text_width - (marker_x - rect.x) - 10,
                         FontRole::MonoSmall),
                    row.header ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    if (scrollbar) {
        draw_scrollbar(canvas, SurfacePanel::Variables);
    }
}

void DebuggerSurface::Impl::draw_breakpoints_panel(Canvas& canvas) {
    const Rect rect = layout.breakpoints;
    if (rect.empty()) {
        return;
    }
    update_scroll(SurfacePanel::Breakpoints);
    const ScrollState& state = scroll_state(SurfacePanel::Breakpoints);
    const std::vector<BreakpointView> breakpoints = session->breakpoints();
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Breakpoints ? ui::theme::kAccent
                                                    : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5,
                "BREAKPOINTS (" + std::to_string(breakpoints.size()) + ")",
                ui::theme::kText, FontRole::UiBold);
    if (breakpoints.empty()) {
        canvas.text(rect.x + 8, rect.y + 32, "(no breakpoints)",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else {
        for (std::size_t index = 0; index < breakpoints.size(); ++index) {
            const int y = rect.y + ui::theme::kPanelHeaderHeight + 4 +
                          (static_cast<int>(index) - state.offset) * row_height();
            if (y < rect.y + ui::theme::kPanelHeaderHeight + 2 ||
                y + row_height() > rect.y + rect.height) {
                continue;
            }
            if (static_cast<int>(index) == selected_breakpoint) {
                canvas.fill(Rect{rect.x + 1, y, rect.width - 2, row_height()},
                            ui::theme::kPanelAlt);
            }
            const BreakpointView& breakpoint = breakpoints[index];
            canvas.text(rect.x + 8, y, breakpoint.enabled ? "[x]" : "[ ]",
                        breakpoint.enabled ? ui::theme::kAccent : ui::theme::kDim,
                        FontRole::MonoSmall);
            std::string text;
            if (breakpoint.has_line) {
                std::string name = breakpoint.file;
                const std::size_t slash = name.find_last_of("/\\");
                if (slash != std::string::npos) {
                    name = name.substr(slash + 1);
                }
                text = name + ":" + std::to_string(breakpoint.line);
            } else {
                text = hex_value(breakpoint.address,
                                 session->layout().address_bits);
            }
            Color color = ui::theme::kDim;
            if (breakpoint.has_line && !line_breakpoint_resolved(breakpoint)) {
                text += "  (unresolved)";
                color = ui::theme::kBad;
            }
            canvas.text(rect.x + 34, y,
                        clip(text, rect.width - 42, FontRole::MonoSmall),
                        color, FontRole::MonoSmall);
        }
    }
    if (state.content > state.visible) {
        draw_scrollbar(canvas, SurfacePanel::Breakpoints);
    }
}

void DebuggerSurface::Impl::draw_stack_panel(Canvas& canvas) {
    const Rect rect = layout.call_stack;
    if (rect.empty()) {
        return;
    }
    update_scroll(SurfacePanel::CallStack);
    const ScrollState& state = scroll_state(SurfacePanel::CallStack);
    const std::vector<FrameView> frames = session->call_stack();
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::CallStack ? ui::theme::kAccent
                                                  : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "CALL STACK", ui::theme::kText,
                FontRole::UiBold);
    if (frames.empty()) {
        canvas.text(rect.x + 8, rect.y + 32, "(no stack frames)",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else {
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const int y = rect.y + ui::theme::kPanelHeaderHeight + 4 +
                          (static_cast<int>(index) - state.offset) * row_height();
            if (y < rect.y + ui::theme::kPanelHeaderHeight + 2 ||
                y + row_height() > rect.y + rect.height) {
                continue;
            }
            if (static_cast<int>(index) == selected_frame) {
                canvas.fill(Rect{rect.x + 1, y, rect.width - 2, row_height()},
                            ui::theme::kPanelAlt);
            }
            canvas.text(rect.x + 8, y,
                        clip("#" + std::to_string(index) + " " +
                                 frames[index].function + "  " +
                                 hex_value(frames[index].pc,
                                           session->layout().address_bits),
                             rect.width - 16, FontRole::MonoSmall),
                        static_cast<int>(index) == selected_frame
                            ? ui::theme::kText
                            : ui::theme::kDim,
                        FontRole::MonoSmall);
        }
    }
}

void DebuggerSurface::Impl::draw_inspector(Canvas& canvas) {
    if (!inspector_open) {
        return;
    }
    canvas.fill(inspector_rect, ui::theme::kPanel);
    canvas.frame(inspector_rect, ui::theme::kAccent);
    canvas.fill(Rect{inspector_rect.x + 1, inspector_rect.y + 1,
                     inspector_rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(inspector_rect.x + 8, inspector_rect.y + 5, "INSPECTOR",
                ui::theme::kAccent, FontRole::UiBold);
    std::string name;
    std::string type;
    std::string value;
    if (inspector_member) {
        name = inspector_member_view.name;
        type = inspector_member_view.type_name;
        value = inspector_member_view.value;
    } else {
        name = inspector_variable.name;
        type = inspector_variable.type_name;
        value = inspector_variable.value;
    }
    canvas.text(inspector_rect.x + 10, inspector_rect.y + 32,
                clip(name + " : " + type, inspector_rect.width - 20,
                     FontRole::MonoSmall),
                ui::theme::kText, FontRole::MonoSmall);
    canvas.text(inspector_rect.x + 10, inspector_rect.y + 52,
                clip("value = " + value +
                         (inspector_member || inspector_variable.location_text.empty()
                              ? std::string{}
                              : "  " + inspector_variable.location_text),
                     inspector_rect.width - 20, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    const std::vector<MemberView> members =
        inspector_member ? session->members(inspector_member_view)
                         : session->members(inspector_variable);
    int y = inspector_rect.y + 76;
    for (const MemberView& member : members) {
        if (y + row_height() > inspector_rect.y + inspector_rect.height) {
            break;
        }
        canvas.text(inspector_rect.x + 10, y,
                    clip(member.name + " = " + member.value,
                         inspector_rect.width - 20, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
        y += row_height();
    }
}


void DebuggerSurface::Impl::draw_state_panel(Canvas& canvas) {
    const Rect rect = layout.state;
    if (rect.empty()) {
        return;
    }
    // Several rows (the flag strip) share one visual line, so count distinct
    // lines here rather than letting update_scroll() rebuild the whole state.
    const std::vector<StateRow> rows = state_rows();
    int content_rows = 0;
    int content_y = -1;
    for (const StateRow& row : rows) {
        if (row.rect.y != content_y) {
            ++content_rows;
            content_y = row.rect.y;
        }
    }
    update_scroll(SurfacePanel::State, content_rows);
    const ScrollState& state = scroll_state(SurfacePanel::State);
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::State ? ui::theme::kAccent
                                              : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "STATE", ui::theme::kText,
                FontRole::UiBold);
    const bool scrollbar = state.content > state.visible;
    const int text_width = rect.width - 16 - (scrollbar ? 8 : 0);
    const int content_top = rect.y + ui::theme::kPanelHeaderHeight + 4;
    const int content_bottom = rect.y + rect.height;
    for (const StateRow& row : rows) {
        const int y = row.rect.y - state.offset * row_height();
        if (y < content_top || y + row_height() > content_bottom) {
            continue;
        }
        if (row.text.empty()) {
            continue;
        }
        std::string text = row.text;
        if (row.kind == StateRow::Kind::Register && state_edit.active &&
            state_edit.group == row.group && state_edit.index == row.index) {
            const std::size_t split = text.find("  ");
            if (split != std::string::npos) {
                text = text.substr(0, split) + "  " + state_edit.buffer + "_";
            }
        }
        Color color = row.kind == StateRow::Kind::Group ? ui::theme::kText
                                                        : ui::theme::kDim;
        if (row.accent) {
            color = ui::theme::kAccent;
        }
        canvas.text(row.rect.x, y, clip(text, text_width, FontRole::MonoSmall),
                    color, FontRole::MonoSmall);
    }
    if (scrollbar) {
        draw_scrollbar(canvas, SurfacePanel::State);
    }
}

void DebuggerSurface::Impl::draw_popup(Canvas& canvas) {
    if (!popup) {
        return;
    }
    canvas.fill(popup_rect, ui::theme::kPanel);
    canvas.frame(popup_rect, ui::theme::kAccent);
    canvas.fill(Rect{popup_rect.x + 1, popup_rect.y + 1, popup_rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(popup_rect.x + 10, popup_rect.y + 5, "SETTINGS",
                ui::theme::kAccent, FontRole::UiBold);
    canvas.text(popup_rect.x + 10, popup_rect.y + 40,
                "Schema-driven settings land in M2.5.",
                ui::theme::kText, FontRole::MonoSmall);
    canvas.text(popup_rect.x + 10, popup_rect.y + 62,
                "Esc or click outside to close.", ui::theme::kDim,
                FontRole::MonoSmall);
}

std::optional<BreakpointView> DebuggerSurface::Impl::line_breakpoint(
    const std::string& file, int line) const {
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (breakpoint.has_line && breakpoint.file == file &&
            breakpoint.line == line) {
            return breakpoint;
        }
    }
    return std::nullopt;
}

std::optional<BreakpointView> DebuggerSurface::Impl::address_breakpoint(
    std::uint64_t address) const {
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (!breakpoint.has_line && breakpoint.address == address) {
            return breakpoint;
        }
    }
    return std::nullopt;
}

std::optional<BreakpointView> DebuggerSurface::Impl::breakpoint_by_id(
    BreakpointId id) const {
    for (const BreakpointView& breakpoint : session->breakpoints()) {
        if (breakpoint.id == id) {
            return breakpoint;
        }
    }
    return std::nullopt;
}

int DebuggerSurface::Impl::menu_row_height() const {
    return std::max(20, Canvas::text_height(FontRole::MonoSmall) + 8);
}

void DebuggerSurface::Impl::build_context_menu(int mode, int x, int y) {
    menu_mode = mode;
    menu_labels.clear();
    menu_actions.clear();
    std::optional<BreakpointView> breakpoint;
    if (mode == 0) {
        breakpoint = line_breakpoint(menu_file, menu_line);
    } else if (mode == 1) {
        breakpoint = address_breakpoint(menu_address);
    } else {
        breakpoint = breakpoint_by_id(menu_breakpoint);
    }
    if (mode == 2) {
        menu_labels = {"REMOVE BREAKPOINT",
                       breakpoint.has_value() && breakpoint->enabled
                           ? "DISABLE BREAKPOINT"
                           : "ENABLE BREAKPOINT"};
        menu_actions = {MenuAction::Remove, MenuAction::ToggleEnabled};
    } else if (breakpoint.has_value()) {
        menu_labels = {"REMOVE BREAKPOINT",
                       breakpoint->enabled ? "DISABLE BREAKPOINT"
                                           : "ENABLE BREAKPOINT",
                       mode == 0 ? "RUN TO LINE" : "RUN TO ADDRESS"};
        menu_actions = {MenuAction::ToggleExists, MenuAction::ToggleEnabled,
                        MenuAction::RunTo};
    } else {
        menu_labels = {"ADD BREAKPOINT",
                       mode == 0 ? "RUN TO LINE" : "RUN TO ADDRESS"};
        menu_actions = {MenuAction::ToggleExists, MenuAction::RunTo};
    }
    int menu_width = 180;
    for (const std::string& label : menu_labels) {
        menu_width = std::max(
            menu_width, Canvas::text_width(label, FontRole::MonoSmall) + 24);
    }
    const int row = menu_row_height();
    const int menu_height = static_cast<int>(menu_labels.size()) * row + 10;
    menu_rect = Rect{x, y, menu_width, menu_height};
    menu_rect.x = std::clamp(menu_rect.x, 0, std::max(0, width - menu_width));
    menu_rect.y = std::clamp(menu_rect.y, 0, std::max(0, height - menu_height));
    menu_open = true;
}

void DebuggerSurface::Impl::activate_context_menu_item(int index) {
    if (index < 0 || index >= static_cast<int>(menu_actions.size())) {
        return;
    }
    switch (menu_actions[static_cast<std::size_t>(index)]) {
    case MenuAction::ToggleExists:
        if (menu_mode == 0) {
            toggle_line_breakpoint(menu_file, menu_line);
        } else {
            toggle_address_breakpoint(menu_address);
        }
        break;
    case MenuAction::ToggleEnabled: {
        const std::optional<BreakpointView> breakpoint =
            menu_mode == 0   ? line_breakpoint(menu_file, menu_line)
            : menu_mode == 1 ? address_breakpoint(menu_address)
                             : breakpoint_by_id(menu_breakpoint);
        if (breakpoint.has_value()) {
            session->set_breakpoint_enabled(breakpoint->id, !breakpoint->enabled);
        }
        break;
    }
    case MenuAction::Remove:
        session->remove_breakpoint(menu_breakpoint);
        break;
    case MenuAction::RunTo:
        running = false;
        if (menu_mode == 0) {
            session->resume_over_current_breakpoint();
            note_stop(session->run_to_line(menu_file, menu_line));
        } else {
            session->resume_over_current_breakpoint();
            note_stop(session->run_to_address(menu_address));
        }
        break;
    }
}

void DebuggerSurface::Impl::draw_context_menu(Canvas& canvas) {
    if (!menu_open) {
        return;
    }
    canvas.fill(menu_rect, ui::theme::kPanel);
    canvas.frame(menu_rect, ui::theme::kAccent);
    const int row = menu_row_height();
    for (std::size_t index = 0; index < menu_labels.size(); ++index) {
        canvas.text(menu_rect.x + 10,
                    menu_rect.y + 5 + static_cast<int>(index) * row,
                    menu_labels[index], ui::theme::kText, FontRole::MonoSmall);
    }
}

void DebuggerSurface::Impl::draw_tooltip(Canvas& canvas) {
    if (!tooltip_visible || tooltip_text.empty()) {
        return;
    }
    canvas.fill(tooltip_rect, ui::theme::kPanel);
    canvas.frame(tooltip_rect, ui::theme::kAccent);
    canvas.text(tooltip_rect.x + 6, tooltip_rect.y + 4,
                clip(tooltip_text, tooltip_rect.width - 12, FontRole::MonoSmall),
                ui::theme::kText, FontRole::MonoSmall);
}

void DebuggerSurface::Impl::render(Canvas& canvas) {
    canvas.clear(ui::theme::kBackground);
    if (editor.open) {
        draw_project_editor(canvas);
        draw_project_editor_confirm(canvas);
        draw_project_editor_external(canvas);
        draw_project_editor_log(canvas);
        return;
    }
    if (wizard.open) {
        draw_project_wizard(canvas);
        return;
    }
    if (chooser_shown()) {
        draw_chooser(canvas);
        // A LOAD/OPEN of an untrusted external project waits in front of the
        // chooser: the user picked the document from here.
        draw_project_load_confirm(canvas);
        return;
    }
    draw_toolbar(canvas);
    sync_source();
    draw_source_panel(canvas);
    draw_disassembly_panel(canvas);
    draw_state_panel(canvas);
    draw_memory_panel(canvas);
    draw_variables_panel(canvas);
    draw_breakpoints_panel(canvas);
    draw_stack_panel(canvas);
    poll_com();
    draw_com_panel(canvas);
    if (video_window && video_window->valid()) {
        const IVideoSource* source = session->video();
        FramebufferView frame;
        if (source != nullptr && source->frame(frame)) {
            video_window->present(frame, video_fit);
        }
    }
    if (display_popped && display_window && display_window->valid()) {
        // The panel drew the grid when the DISPLAY tab is active; when another
        // tab is showing, refresh from the target here so the pop-out stays live.
        if (!display_tab || !display_available()) {
            ITextDisplay* source = session->text_display();
            TextDisplayView view;
            if (source != nullptr && source->frame(view)) {
                refresh_display_canvas(view);
            }
        }
        // Present only when the diff (or the opening) says the frame changed; the
        // Windows and SDL2 presenters repaint a resize from their retained copy.
        if (display_present_pending) {
            present_display_window();
        }
    }
    draw_status_bar(canvas);
    draw_popup(canvas);
    draw_context_menu(canvas);
    draw_source_menu(canvas);
    draw_inspector(canvas);
    draw_tooltip(canvas);
    draw_settings(canvas);
    // The BUILD ERROR popup is the topmost single-source overlay; a waiting
    // LOAD/OPEN trust decision is above it because it owns the whole input path.
    draw_build_error(canvas);
    draw_project_load_confirm(canvas);
}

DebuggerSurface::Impl::ToolbarAction DebuggerSurface::Impl::toolbar_at(int x,
                                                                       int y) const {
    if (layout.toolbar_run.contains(x, y)) return ToolbarAction::Run;
    if (layout.toolbar_reset.contains(x, y)) return ToolbarAction::Reset;
    if (layout.toolbar_load.contains(x, y)) return ToolbarAction::Load;
    if (layout.toolbar_build.contains(x, y)) return ToolbarAction::Build;
    if (!layout.toolbar_error.empty() &&
        layout.toolbar_error.contains(x, y)) {
        return ToolbarAction::ShowError;
    }
    if (!layout.toolbar_project.empty() &&
        layout.toolbar_project.contains(x, y)) {
        return ToolbarAction::Project;
    }
    if (layout.kernel_visible && layout.toolbar_kernel.contains(x, y)) {
        return ToolbarAction::Kernel;
    }
    if (layout.step_visible) {
        if (layout.toolbar_over.contains(x, y)) return ToolbarAction::StepOver;
        if (layout.toolbar_in.contains(x, y)) return ToolbarAction::StepIn;
        if (layout.toolbar_out.contains(x, y)) return ToolbarAction::StepOut;
        if (layout.toolbar_breakpoint.contains(x, y)) {
            return ToolbarAction::ToggleBreakpoint;
        }
    }
    if (layout.toolbar_clr.contains(x, y)) return ToolbarAction::Clr;
    if (!layout.toolbar_video.empty() &&
        layout.toolbar_video.contains(x, y)) {
        return ToolbarAction::Video;
    }
    if (layout.toolbar_gear.contains(x, y)) return ToolbarAction::Gear;
    return ToolbarAction::None;
}

void DebuggerSurface::Impl::activate(ToolbarAction action) {
    std::string error;
    // Any toolbar action supersedes the previous load's target notice.
    load_notice.clear();
    switch (action) {
    case ToolbarAction::None:
        return;
    case ToolbarAction::Run:
        running = !running;
        if (running) {
            begin_run();
        } else {
            session->pause();
        }
        return;
    case ToolbarAction::Reset:
        running = false;
        error_text.clear();
        if (host->last_load_was_source()) {
            const std::vector<BreakpointView> breakpoints = session->breakpoints();
            for (const BreakpointView& breakpoint : breakpoints) {
                if (!breakpoint.has_line) {
                    session->remove_breakpoint(breakpoint.id);
                }
            }
        }
        if (session->restart(error)) {
            clear_build_error();
        } else if (!error.empty()) {
            // A source RESET rebuilds through the session's reload handler; when
            // it returns compiler/linker diagnostics the complete output is
            // retained in the popup instead of the status bar.
            show_action_error(error, false);
        }
        return;
    case ToolbarAction::Load: {
        running = false;
        session->pause();
        error_text.clear();
        const std::string before = host->active_target();
        if (host->choose_and_load(error)) {
            clear_build_error();
            note_load_result(before);
        } else if (project_load_confirm_begin()) {
            // A project with an untrusted external build command: the host
            // stopped before running it and the confirmation card owns the
            // screen. Nothing has been built or loaded.
        } else if (!error.empty()) {
            // LOAD builds a source before loading it, so a failure can carry the
            // same build diagnostics as BUILD.
            show_action_error(error, false);
        }
        return;
    }
    case ToolbarAction::Build:
        // On an open project BUILD opens the manager's Build tab; a single-source
        // session keeps the rebuild-and-reload meaning (docs/project-manager-plan
        // §5.4).
        if (project_editor_available()) {
            open_project_editor(4);
            return;
        }
        // BUILD rebuilds a source program and reloads it; RESET restarts what is
        // already loaded.
        running = false;
        session->pause();
        error_text.clear();
        if (host->reload(error)) {
            clear_build_error();
        } else if (!error.empty()) {
            // A single-source build failure always opens the copyable popup.
            show_action_error(error, true);
        }
        return;
    case ToolbarAction::ShowError:
        if (!build_error_text.empty()) {
            build_error_open = true;
            build_error_scroll = 0;
            build_error_notice.clear();
            recompute_layout();
        }
        return;
    case ToolbarAction::Project:
        if (project_editor_available()) {
            open_project_editor(0);
        }
        return;
    case ToolbarAction::StepOver:
        // Source-level by default; the disassembly pane's own OVER remains
        // instruction-level, and focusing it switches these toolbar buttons too.
        step_and_note(focus == SurfacePanel::Disassembly
                          ? StepMode::InstructionOver
                          : StepMode::LineOver);
        selected_frame = 0;
        return;
    case ToolbarAction::StepIn:
        step_and_note(focus == SurfacePanel::Disassembly ? StepMode::Instruction
                                                         : StepMode::LineIn);
        selected_frame = 0;
        return;
    case ToolbarAction::StepOut:
        running = false;
        session->resume_over_current_breakpoint();
        note_stop(session->step(focus == SurfacePanel::Disassembly
                                    ? StepMode::InstructionOut
                                    : StepMode::LineOut));
        selected_frame = 0;
        return;
    case ToolbarAction::ToggleBreakpoint:
        toggle_current_line_breakpoint();
        return;
    case ToolbarAction::Kernel:
        if (!layout.kernel_visible) {
            return;
        }
        running = false;
        session->pause();
        error_text.clear();
        if (host->load_kernel(error)) {
            clear_build_error();
        } else if (!error.empty()) {
            show_action_error(error, false);
        }
        return;
    case ToolbarAction::Clr:
        session->reset_stats();
        return;
    case ToolbarAction::Video:
        if (layout.toolbar_video.empty()) {
            return;
        }
        // The toolbar VIDEO toggle selects the framebuffer preview; DISPLAY is a
        // separate device tab and is not the same thing.
        video_tab = !video_tab;
        display_tab = false;
        display_tab_chosen = true;
        display_guest_focus = false;
        if (!video_tab) {
            video_guest_focus = false;
        }
        return;
    case ToolbarAction::Gear:
        open_settings();
        return;
    }
}

void DebuggerSurface::Impl::show_action_error(const std::string& error,
                                              bool auto_open,
                                              std::string_view heading) {
    if (error.empty()) {
        return;
    }
    // The host still gets the complete text for its own logging.
    host->show_error(error);
    const bool diagnostics = has_build_diagnostics(error);
    if (!auto_open && !diagnostics) {
        // An ordinary one-line load/reset refusal stays a status-bar message.
        error_text = error;
        return;
    }
    // The status bar keeps the failing tool's line; the popup holds everything.
    error_text = first_error_line(error);
    build_error_text = error;
    build_error_heading = heading.empty() ? std::string("BUILD ERROR")
                                          : std::string(heading);
    build_error_open = true;
    build_error_scroll = 0;
    build_error_notice.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::clear_build_error() {
    if (build_error_text.empty() && !build_error_open) {
        return;
    }
    build_error_text.clear();
    build_error_notice.clear();
    build_error_scroll = 0;
    build_error_open = false;
    recompute_layout();
}

void DebuggerSurface::Impl::copy_build_error() {
    if (build_error_text.empty()) {
        return;
    }
    // The whole retained text goes to the clipboard; a host without a clipboard
    // says so without dropping the text from the popup.
    if (host->set_clipboard_text(build_error_text)) {
        build_error_notice = "copied the complete error to the clipboard";
    } else {
        build_error_notice =
            "clipboard unavailable; the complete error is still shown";
    }
    recompute_layout();
}

void DebuggerSurface::Impl::close_build_error() {
    // The text is kept so the toolbar's ERROR button can reopen it.
    build_error_open = false;
    recompute_layout();
}

std::vector<std::string> DebuggerSurface::Impl::build_error_lines() const {
    if (build_error_text.empty()) {
        return {};
    }
    const int pixel_width =
        std::max(40, layout.build_error_content.width - 16);
    return wrap_error_lines(build_error_text, pixel_width, FontRole::MonoSmall);
}

int DebuggerSurface::Impl::build_error_line_count() const {
    return static_cast<int>(build_error_lines().size());
}

bool DebuggerSurface::Impl::build_error_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        close_build_error();
        return true;
    }
    if (event.control &&
        (event.character == 'c' || event.character == 'C' ||
         event.key == 'C')) {
        copy_build_error();
        return true;
    }
    const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
    const int visible_lines =
        std::max(1, layout.build_error_content.height / line_step);
    const int max_scroll =
        std::max(0, build_error_line_count() - visible_lines);
    if (event.key == platform::key::PageUp) {
        build_error_scroll = std::max(0, build_error_scroll - visible_lines);
        return true;
    }
    if (event.key == platform::key::PageDown) {
        build_error_scroll =
            std::min(max_scroll, build_error_scroll + visible_lines);
        return true;
    }
    if (event.key == platform::key::Up) {
        build_error_scroll = std::max(0, build_error_scroll - 1);
        return true;
    }
    if (event.key == platform::key::Down) {
        build_error_scroll = std::min(max_scroll, build_error_scroll + 1);
        return true;
    }
    if (event.key == platform::key::Home) {
        build_error_scroll = 0;
        return true;
    }
    if (event.key == platform::key::End) {
        build_error_scroll = max_scroll;
        return true;
    }
    // Read-only modal: every key is consumed so an unhandled one never quits.
    return true;
}

void DebuggerSurface::Impl::build_error_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.build_error_copy.contains(event.x, event.y)) {
        copy_build_error();
        return;
    }
    if (layout.build_error_close.contains(event.x, event.y)) {
        close_build_error();
        return;
    }
    // A click outside the card leaves the read-only popup open, like the project
    // editor's build-log overlay.
}

void DebuggerSurface::Impl::draw_build_error(Canvas& canvas) {
    if (!build_error_open) {
        return;
    }
    const Rect card = layout.build_error_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kBad);
    const int left = card.x + 20;
    const std::string heading = build_error_heading.empty()
                                    ? std::string("BUILD ERROR")
                                    : build_error_heading;
    canvas.text(left, card.y + 14, heading, ui::theme::kText,
                FontRole::UiBold);
    canvas.text(left + Canvas::text_width(heading, FontRole::UiBold) + 16,
                card.y + 17, "read-only; Ctrl+C copies all", ui::theme::kDim,
                FontRole::MonoSmall);

    const Rect content = layout.build_error_content;
    canvas.fill(content, ui::theme::kBackground);
    canvas.frame(content, ui::theme::kBorder);
    const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
    const int visible_lines = std::max(1, content.height / line_step);
    const std::vector<std::string> lines = build_error_lines();
    const int max_scroll = std::max(
        0, static_cast<int>(lines.size()) - visible_lines);
    build_error_scroll = std::clamp(build_error_scroll, 0, max_scroll);
    const int first = build_error_scroll;
    const int last =
        std::min(static_cast<int>(lines.size()), first + visible_lines);
    for (int index = first; index < last; ++index) {
        const int y = content.y + 6 + (index - first) * line_step;
        canvas.text(content.x + 8, y,
                    lines[static_cast<std::size_t>(index)], ui::theme::kText,
                    FontRole::MonoSmall);
    }
    if (max_scroll > 0) {
        const int track_x = content.x + content.width - 8;
        const int track_height = content.height - 8;
        const int thumb_height = std::max(
            18, track_height * visible_lines /
                    static_cast<int>(lines.size()));
        const int thumb_y =
            content.y + 4 +
            (track_height - thumb_height) * first / std::max(1, max_scroll);
        canvas.fill(Rect{track_x, content.y + 4, 3, track_height},
                    ui::theme::kBorder);
        canvas.fill(Rect{track_x, thumb_y, 3, thumb_height},
                    ui::theme::kAccent);
    }
    const int hint_y = card.y + card.height - 62;
    if (!build_error_notice.empty()) {
        canvas.text(left, hint_y,
                    clip(build_error_notice, card.width - 40,
                         FontRole::MonoSmall),
                    ui::theme::kAccent, FontRole::MonoSmall);
    } else {
        canvas.text(left, hint_y,
                    "PageUp/PageDown or Up/Down scrolls. COPY puts the complete "
                    "error on the clipboard.",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.build_error_close, "CLOSE", false);
    draw_chooser_button(canvas, layout.build_error_copy, "COPY", false);
}

void DebuggerSurface::Impl::mouse_down(const platform::Event& event) {
    if (load_confirm.visible) {
        project_load_confirm_click(event);
        return;
    }
    if (editor.open) {
        project_editor_click(event);
        return;
    }
    if (wizard.open) {
        wizard_click(event);
        return;
    }
    if (chooser_shown()) {
        chooser_mouse(event);
        return;
    }
    // The error popup is drawn above the settings dialog (see key_down); a click
    // that misses its card is consumed there, so it cannot close the dialog
    // behind it while the user is reading the failure.
    if (build_error_open) {
        build_error_click(event);
        return;
    }
    if (settings_open) {
        settings_click(event);
        return;
    }
    if (source_state.menu) {
        const bool inside = source_state.menu_rect.contains(event.x, event.y);
        if (inside) {
            const int index = (event.y - source_state.menu_rect.y - 4) / 16;
            if (index >= 0 &&
                index < static_cast<int>(session->info().sources.size())) {
                load_source(index);
                source_state.pinned = true;
                source_state.pinned_by_menu = true;
                source_state.pinned_pc = session->pc();
            }
        }
        source_state.menu = false;
        return;
    }
    if (inspector_open) {
        if (!inspector_rect.contains(event.x, event.y)) {
            inspector_open = false;
        } else {
            return;
        }
    }
    if (menu_open) {
        if (menu_rect.contains(event.x, event.y)) {
            const int index = (event.y - (menu_rect.y + 5)) / menu_row_height();
            activate_context_menu_item(index);
        }
        menu_open = false;
        return;
    }
    if (popup) {
        if (!popup_rect.contains(event.x, event.y)) {
            popup = false;
        }
        return;
    }
    const ToolbarAction action = toolbar_at(event.x, event.y);
    if (action != ToolbarAction::None) {
        display_guest_focus = false;
        activate(action);
        return;
    }
    const SurfacePanel panel = panel_at(event.x, event.y);
    if (panel == SurfacePanel::None) {
        focus = SurfacePanel::None;
        display_guest_focus = false;
        return;
    }
    focus = panel;
    if (panel != SurfacePanel::Com) {
        display_guest_focus = false;
    }

    if (panel == SurfacePanel::Source) {
        if (layout.source_dropdown.contains(event.x, event.y)) {
            const std::vector<SourceFile>& sources = session->info().sources;
            const int count = static_cast<int>(sources.size());
            // Widen the list to the longest path (MAX_PATH-sized paths are
            // common) but never past the window; the renderer keeps the right
            // side, which is the distinctive file name.
            int longest = static_cast<int>(layout.source_dropdown.width);
            for (const SourceFile& source : sources) {
                longest = std::max(
                    longest, Canvas::text_width(host_path(source.path),
                                                FontRole::MonoSmall) +
                                 24);
            }
            const int menu_x = layout.source_dropdown.x;
            const int max_width = std::max(160, width - menu_x - 12);
            const int menu_width = std::min(std::max(240, longest), max_width);
            int y = layout.source_dropdown.y + layout.source_dropdown.height;
            int menu_height = count * 16 + 8;
            const int below = layout.status.y - y - 4;
            const int above = layout.source_dropdown.y - 4;
            if (below >= 20) {
                menu_height = std::min(menu_height, below);
            } else if (above >= 20) {
                menu_height = std::min(menu_height, above);
                y = layout.source_dropdown.y - menu_height;
            } else {
                menu_height = std::max(20, below);
            }
            source_state.menu_rect = Rect{menu_x, y, menu_width, menu_height};
            source_state.menu = true;
            return;
        }
        if (layout.source_pin.contains(event.x, event.y)) {
            if (source_state.pinned_by_menu) {
                // A second, explicit decision: keep this file pinned.
                source_state.pinned_by_menu = false;
            } else {
                source_state.pinned = !source_state.pinned;
            }
            return;
        }
        if (layout.source_over.contains(event.x, event.y)) {
            step_and_note(StepMode::LineOver);
            selected_frame = 0;
            return;
        }
        if (layout.source_in.contains(event.x, event.y)) {
            step_and_note(StepMode::LineIn);
            selected_frame = 0;
            return;
        }
        if (layout.source_out.contains(event.x, event.y)) {
            step_and_note(StepMode::LineOut);
            selected_frame = 0;
            return;
        }
        const SourceFile* source = current_source();
        const int row = (event.y - (layout.source.y + 28)) / row_height();
        update_scroll(SurfacePanel::Source);
        const int line = scroll_state(SurfacePanel::Source).offset + row + 1;
        const bool valid_line = source != nullptr && line > 0 &&
                                line <= static_cast<int>(source_state.text.size());
        if (event.button == 1 && valid_line) {
            menu_file = source->path;
            menu_line = line;
            build_context_menu(0, event.x, event.y);
            return;
        }
        if (event.button == 0 && valid_line &&
            event.x < layout.source.x + 58) {
            toggle_line_breakpoint(source->path, line);
            return;
        }
        if (event.button == 0) {
            scroll_click(panel, event.x, event.y);
        }
        return;
    }

    if (panel == SurfacePanel::Disassembly) {
        if (layout.disassembly_over.contains(event.x, event.y)) {
            step_and_note(StepMode::InstructionOver);
            selected_frame = 0;
            return;
        }
        if (layout.disassembly_in.contains(event.x, event.y)) {
            step_and_note(StepMode::Instruction);
            selected_frame = 0;
            return;
        }
        if (layout.disassembly_out.contains(event.x, event.y)) {
            step_and_note(StepMode::InstructionOut);
            selected_frame = 0;
            return;
        }
        update_scroll(SurfacePanel::Disassembly);
        if (event.button == 0 &&
            scroll_state(SurfacePanel::Disassembly).track.contains(event.x,
                                                                   event.y)) {
            scroll_click(SurfacePanel::Disassembly, event.x, event.y);
            return;
        }
        const int row =
            (event.y - (layout.disassembly.y + 28)) / row_height();
        if (row >= 0 && row < scroll_state(SurfacePanel::Disassembly).visible) {
            const std::uint64_t address = disasm_address_at(row);
            if (event.button == 1) {
                menu_address = address;
                build_context_menu(1, event.x, event.y);
                return;
            }
            if (event.button == 0 &&
                event.x < layout.disassembly.x + 18) {
                toggle_address_breakpoint(address);
                return;
            }
        }
        return;
    }

    if (panel == SurfacePanel::Memory) {
        if (layout.memory_map_toggle.contains(event.x, event.y)) {
            memory_map_view = !memory_map_view;
            editing = false;
            edit_buffer.clear();
            memory_edit_byte = static_cast<std::uint64_t>(-1);
            memory_byte_buffer.clear();
            focus = SurfacePanel::Memory;
            scroll_state(SurfacePanel::Memory).offset = 0;
            update_scroll(SurfacePanel::Memory);
            return;
        }
        if (!memory_map_view &&
            layout.memory_address.contains(event.x, event.y)) {
            focus = SurfacePanel::Memory;
            editing = true;
            edit_buffer.clear();
            return;
        }
        update_scroll(SurfacePanel::Memory);
        if (event.x >= layout.memory.x + layout.memory.width - 12) {
            scroll_click(SurfacePanel::Memory, event.x, event.y);
            return;
        }
        if (memory_map_view) {
            return;
        }
        const int offset = scroll_state(SurfacePanel::Memory).offset;
        const int row = (event.y - (layout.memory.y + 28)) / 20;
        const int byte_x = layout.memory.x + 8 + memory_byte_prefix_width();
        const int column = (event.x - byte_x) / memory_byte_cell_width();
        if (row >= 0 && row < 16 && column >= 0 && column < 8) {
            memory_edit_byte = memory_base +
                               static_cast<std::uint64_t>(row + offset) * 8U +
                               static_cast<std::uint64_t>(column);
            memory_byte_buffer.clear();
            editing = false;
            return;
        }
        return;
    }

    if (panel == SurfacePanel::Variables) {
        update_scroll(SurfacePanel::Variables);
        const int offset = scroll_state(SurfacePanel::Variables).offset;
        for (const VarRow& row : variable_rows()) {
            Rect rect = row.rect;
            rect.y -= offset * row_height();
            if (!rect.contains(event.x, event.y) || row.header) {
                continue;
            }
            const int marker_x = rect.x + row.depth * 12;
            if (event.x < marker_x + 16 && row.expandable) {
                if (row.expanded) {
                    expanded.erase(row.key);
                } else {
                    expanded.insert(row.key);
                }
                return;
            }
            selected_variable = row.key;
            if (event.button == 0 && !row.header && !row.has_member) {
                if (row.variable.has_pointer_target) {
                    memory_base = row.variable.pointer_target;
                    scroll_state(SurfacePanel::Memory).offset = 0;
                } else if (row.variable.has_storage_address) {
                    memory_base = row.variable.storage_address;
                    scroll_state(SurfacePanel::Memory).offset = 0;
                }
            }
            if (event.button == 1) {
                inspector_member = row.has_member;
                inspector_variable = row.variable;
                inspector_member_view = row.member;
                inspector_open = true;
                // Open beside the Variables panel, not over it: the left edge
                // starts just past the panel and the box grows upward from the
                // panel's bottom edge, capped to the available space.
                constexpr int kInspectorWidth = 320;
                const std::vector<MemberView> members =
                    inspector_member ? session->members(inspector_member_view)
                                     : session->members(inspector_variable);
                const int needed = 84 + static_cast<int>(members.size()) * row_height();
                const int panel_bottom =
                    layout.variables.y + layout.variables.height;
                const int available = std::max(160, panel_bottom - 8);
                const int inspector_height =
                    std::clamp(needed, 160, available);
                int x = layout.variables.x + layout.variables.width + 4;
                x = std::clamp(x, 0, std::max(0, width - kInspectorWidth - 8));
                const int y = std::max(8, panel_bottom - inspector_height - 4);
                inspector_rect = Rect{x, y, kInspectorWidth, inspector_height};
            }
            return;
        }
        return;
    }

    if (panel == SurfacePanel::Breakpoints) {
        update_scroll(SurfacePanel::Breakpoints);
        const int offset = scroll_state(SurfacePanel::Breakpoints).offset;
        const std::vector<BreakpointView> breakpoints = session->breakpoints();
        const int index = (event.y - (layout.breakpoints.y + 28)) / row_height() +
                          offset;
        if (index >= 0 && index < static_cast<int>(breakpoints.size())) {
            const BreakpointView& breakpoint = breakpoints[
                static_cast<std::size_t>(index)];
            if (event.x < layout.breakpoints.x + 34) {
                session->set_breakpoint_enabled(breakpoint.id, !breakpoint.enabled);
                return;
            }
            selected_breakpoint = index;
            if (event.button == 1) {
                menu_breakpoint = breakpoint.id;
                build_context_menu(2, event.x, event.y);
                return;
            }
            if (breakpoint.has_line) {
                const std::vector<SourceFile>& sources = session->info().sources;
                for (std::size_t source_index = 0; source_index < sources.size();
                     ++source_index) {
                    if (sources[source_index].path == breakpoint.file) {
                        load_source(static_cast<int>(source_index));
                        source_state.pinned = true;
                        update_scroll(SurfacePanel::Source);
                        ScrollState& source_scroll =
                            scroll_state(SurfacePanel::Source);
                        source_scroll.offset = ui::clamp_scroll(
                            breakpoint.line - 1 - source_scroll.visible / 2,
                            source_scroll.content, source_scroll.visible);
                        break;
                    }
                }
            } else {
                const TargetLayout& target = session->layout();
                const unsigned alignment =
                    std::max(1U, target.instruction_alignment);
                disasm_base = target.variable_instruction_length
                                  ? breakpoint.address
                                  : (breakpoint.address > 8ULL * alignment
                                         ? breakpoint.address - 8ULL * alignment
                                         : 0);
            }
        }
        return;
    }

    if (panel == SurfacePanel::CallStack) {
        const std::vector<FrameView> frames = session->call_stack();
        const int offset = scroll_state(SurfacePanel::CallStack).offset;
        const int index = (event.y - (layout.call_stack.y + 28)) / row_height() +
                          offset;
        if (index >= 0 && index < static_cast<int>(frames.size())) {
            selected_frame = index;
        }
        return;
    }

    if (panel == SurfacePanel::Com) {
        if (display_available() &&
            layout.video_tab_display.contains(event.x, event.y)) {
            display_tab = true;
            display_tab_chosen = true;
            video_tab = false;
            display_guest_focus = false;
            video_guest_focus = false;
            return;
        }
        if (session->com_port() != nullptr &&
            layout.video_tab_com.contains(event.x, event.y)) {
            video_tab = false;
            display_tab = false;
            display_tab_chosen = true;
            video_guest_focus = false;
            display_guest_focus = false;
            return;
        }
        if (session->video() != nullptr &&
            layout.video_tab_video.contains(event.x, event.y)) {
            video_tab = true;
            display_tab = false;
            display_tab_chosen = true;
            display_guest_focus = false;
            return;
        }
        if (display_tab && display_available() &&
            layout.video_pop_out.contains(event.x, event.y)) {
            if (display_popped) {
                if (display_window) {
                    display_window->destroy();
                }
                display_popped = false;
            } else {
                if (!display_window) {
                    display_window = platform::create_video_window();
                }
                // Open at the grid's natural size, not a fixed 640x480: the
                // cell metrics follow ui.display_font_scale, so a fixed window
                // makes the display-scale setting invisible here by fitting the
                // larger grid back down. The window is aspect-locked after this.
                const Point popout = display_popout_size();
                if (display_window &&
                    display_window->create("krdbg display", popout.x,
                                           popout.y)) {
                    display_window->set_resize_unit(display_cell_width(),
                                                    display_cell_height());
                    const ITextDisplay* display = session->text_display();
                    const bool locked =
                        display != nullptr && display->grid_locked();
                    display_window->set_resizable(!locked);
                    display_window->set_aspect_locked(locked);
                    display_popped = true;
                    // The pop-out opens on the current frame even if the next
                    // tick would find the display unchanged.
                    display_present_pending = true;
                }
            }
            return;
        }
        if (session->video() != nullptr &&
            layout.video_pop_out.contains(event.x, event.y)) {
            if (video_popped) {
                if (video_window) {
                    video_window->destroy();
                }
                video_popped = false;
            } else {
                if (!video_window) {
                    video_window = platform::create_video_window();
                }
                if (video_window &&
                    video_window->create("krdbg video", video_popout_width,
                                         video_popout_height)) {
                    video_popped = true;
                }
            }
            return;
        }
        if ((video_tab || !display_available()) &&
            layout.video_fit.contains(event.x, event.y)) {
            video_fit = !video_fit;
            return;
        }
        if (display_tab && display_available() &&
            layout.display_preview.contains(event.x, event.y)) {
            int row = 0;
            int col = 0;
            ITextDisplay* display = session->text_display();
            if (display != nullptr &&
                display_cell_at(event.x, event.y, row, col)) {
                std::uint16_t buttons = static_cast<std::uint16_t>(
                    TextButton::Left);
                if (event.button == 1) {
                    buttons = static_cast<std::uint16_t>(TextButton::Right);
                } else if (event.button == 2) {
                    buttons = static_cast<std::uint16_t>(TextButton::Middle);
                }
                display->send_click(row, col, buttons);
            }
            display_guest_focus = true;
            video_guest_focus = false;
            return;
        }
        if (video_tab && layout.video_preview.contains(event.x, event.y)) {
            if (event.button == 1) {
                const IVideoSource* source = session->video();
                FramebufferView frame;
                const std::uint64_t base =
                    source != nullptr ? source->framebuffer_base() : 0;
                if (source != nullptr && base != 0 && source->frame(frame) &&
                    frame.width > 0 && frame.height > 0) {
                    const Rect fit = ui::fit_rect(
                        frame.width, frame.height,
                        layout.video_preview.width,
                        layout.video_preview.height);
                    const Rect target{
                        layout.video_preview.x + fit.x,
                        layout.video_preview.y + fit.y, fit.width, fit.height};
                    if (target.contains(event.x, event.y)) {
                        const int pixel_x =
                            (event.x - target.x) * frame.width / target.width;
                        const int pixel_y =
                            (event.y - target.y) * frame.height / target.height;
                        memory_base =
                            base + static_cast<std::uint64_t>(
                                       (pixel_y * frame.width + pixel_x) * 4);
                        focus = SurfacePanel::Memory;
                        video_guest_focus = false;
                        scroll_state(SurfacePanel::Memory).offset = 0;
                        return;
                    }
                }
            }
            video_guest_focus = true;
            return;
        }
        if (!video_tab && !display_tab) {
            video_guest_focus = false;
            scroll_click(panel, event.x, event.y);
        }
        return;
    }

    if (panel == SurfacePanel::State) {
        update_scroll(SurfacePanel::State);
        const int offset = scroll_state(SurfacePanel::State).offset;
        for (const StateRow& row : state_rows()) {
            Rect rect = row.rect;
            rect.y -= offset * row_height();
            if (!rect.contains(event.x, event.y)) {
                continue;
            }
            if (row.kind == StateRow::Kind::Context) {
                session->select_context(row.context_id);
                selected_frame = 0;
                return;
            }
            if (row.kind == StateRow::Kind::Register) {
                if (row.format != ValueFormat::Float32 &&
                    row.format != ValueFormat::Float64 &&
                    row.format != ValueFormat::Char &&
                    row.format != ValueFormat::Bool) {
                    ScalarValue value;
                    if (session->read_value(row.group, row.index, value)) {
                        memory_base = value.bits;
                        scroll_state(SurfacePanel::Memory).offset = 0;
                    }
                }
                state_edit.active = true;
                state_edit.group = row.group;
                state_edit.index = row.index;
                state_edit.bits = row.bits;
                state_edit.format = row.format;
                state_edit.buffer.clear();
                editing = false;
                return;
            }
            if (row.kind == StateRow::Kind::Flag) {
                std::uint64_t bits = 0;
                session->read_flags(bits);
                if (row.index >= 0 &&
                    row.index < static_cast<int>(session->layout().flags.size())) {
                    bits ^= 1ULL << session->layout().flags[
                        static_cast<std::size_t>(row.index)].bit;
                    session->write_flags(bits);
                }
                return;
            }
            return;
        }
        return;
    }

    scroll_click(panel, event.x, event.y);
}

void DebuggerSurface::Impl::mouse_up() {
    for (ScrollState& state : scrolls) {
        state.dragging = false;
    }
}

void DebuggerSurface::Impl::mouse_move(const platform::Event& event) {
    if (editor.open) {
        // The editor has no hover feedback; keep the debugger's panel focus and
        // tooltips from surviving behind the modal.
        chooser_hover = kChooserHitNone;
        tooltip_visible = false;
        return;
    }
    if (wizard.open) {
        // The wizard has no hover feedback; keep a stale chooser hover from
        // surviving behind the modal.
        chooser_hover = kChooserHitNone;
        return;
    }
    if (chooser_shown()) {
        chooser_hover = chooser_hit(event.x, event.y);
        return;
    }
    tooltip_visible = false;
    for (int index = 0; index < kPanelCount; ++index) {
        const auto panel = static_cast<SurfacePanel>(index);
        if (scroll_state(panel).dragging) {
            scroll_drag(panel, event.y);
        }
    }

    const SurfacePanel panel = panel_at(event.x, event.y);
    // Hovering a panel makes it the keyboard target (step granularity and the
    // scroll keys); overlays and the toolbar keep whatever focus they had.
    if (panel != SurfacePanel::None && !popup && !menu_open &&
        !source_state.menu && !settings_open &&
        !layout.toolbar.contains(event.x, event.y)) {
        focus = panel;
    }
    std::string text;
    if (layout.toolbar.contains(event.x, event.y)) {
        const auto over = [&event](const Rect& rect) {
            return !rect.empty() && rect.contains(event.x, event.y);
        };
        if (over(layout.toolbar_run)) {
            text = "F5 run or pause";
        } else if (over(layout.toolbar_reset)) {
            text = "Restart the loaded program; line breakpoints survive";
        } else if (over(layout.toolbar_load)) {
            text = "Open an image or build a source file";
        } else if (over(layout.toolbar_build)) {
            text = project_editor_available()
                       ? "Build the project target (project manager)"
                       : "Rebuild the loaded source and reload it";
        } else if (over(layout.toolbar_project)) {
            text = "Project manager: sources, targets, libraries and build";
        } else if (over(layout.toolbar_kernel)) {
            text = "Load the kernel and user program";
        } else if (over(layout.toolbar_over)) {
            text = "F10 step over one source line (instruction in the disassembly pane)";
        } else if (over(layout.toolbar_in)) {
            text = "F11 step into one source line (instruction in the disassembly pane)";
        } else if (over(layout.toolbar_out)) {
            text = "Shift+F11 step out of the frame (instruction in the disassembly pane)";
        } else if (over(layout.toolbar_breakpoint)) {
            text = "F9 toggle a breakpoint on the current line";
        } else if (over(layout.toolbar_clr)) {
            text = "Clear the instruction, time and IPS counters";
        } else if (over(layout.toolbar_video)) {
            text = "Show the video tab";
        } else if (over(layout.toolbar_gear)) {
            text = "Settings";
        }
    } else if (panel == SurfacePanel::State) {
        update_scroll(SurfacePanel::State);
        const int offset = scroll_state(SurfacePanel::State).offset;
        for (const StateRow& row : state_rows()) {
            Rect rect = row.rect;
            rect.y -= offset * row_height();
            if (!rect.contains(event.x, event.y)) {
                continue;
            }
            if (row.kind == StateRow::Kind::Register) {
                for (const RegisterGroup& group : session->layout().groups) {
                    if (group.id != row.group ||
                        row.index >= static_cast<int>(group.registers.size())) {
                        continue;
                    }
                    const RegisterDef& def = group.registers[
                        static_cast<std::size_t>(row.index)];
                    const char* format = "hex";
                    switch (def.format) {
                    case ValueFormat::Hex: format = "hex"; break;
                    case ValueFormat::Unsigned: format = "unsigned"; break;
                    case ValueFormat::Signed: format = "signed"; break;
                    case ValueFormat::Float32: format = "float32"; break;
                    case ValueFormat::Float64: format = "float64"; break;
                    case ValueFormat::Char: format = "char"; break;
                    case ValueFormat::Bool: format = "bool"; break;
                    }
                    text = group.title + " / " + def.label + " / " +
                           std::to_string(def.bits) + "-bit " + format;
                    break;
                }
            } else if (row.kind == StateRow::Kind::Flag &&
                       row.index >= 0 &&
                       row.index < static_cast<int>(session->layout().flags.size())) {
                const FlagDef& flag = session->layout().flags[
                    static_cast<std::size_t>(row.index)];
                text = flag.label + ": " + flag.description;
            } else if (row.kind == StateRow::Kind::Context) {
                text = "select this core or thread context";
            }
            break;
        }
    } else if (panel == SurfacePanel::Disassembly && program.loaded) {
        const int row =
            (event.y - (layout.disassembly.y + 28)) / row_height();
        if (row >= 0 && row < scroll_state(SurfacePanel::Disassembly).visible) {
            const std::uint64_t address = disasm_address_at(row);
            InstructionView instruction;
            if (address != 0 && session->disassemble(address, instruction)) {
                text = instruction.help.empty()
                           ? instruction.mnemonic + " " + instruction.operands
                           : instruction.help;
            }
        }
    } else if (panel == SurfacePanel::Variables) {
        update_scroll(SurfacePanel::Variables);
        const int offset = scroll_state(SurfacePanel::Variables).offset;
        for (const VarRow& row : variable_rows()) {
            Rect rect = row.rect;
            rect.y -= offset * row_height();
            if (!rect.contains(event.x, event.y) || row.header) {
                continue;
            }
            const std::string& type =
                row.has_member ? row.member.type_name : row.variable.type_name;
            text = (row.has_member ? row.member.name : row.variable.name) + " : " +
                   type + " = " + row.value;
            if (!row.has_member && !row.variable.location_text.empty()) {
                text += "  " + row.variable.location_text;
            }
            break;
        }
    } else if (panel == SurfacePanel::Breakpoints && program.loaded) {
        update_scroll(SurfacePanel::Breakpoints);
        const int offset = scroll_state(SurfacePanel::Breakpoints).offset;
        const int index = (event.y - (layout.breakpoints.y + 28)) / row_height() +
                          offset;
        const std::vector<BreakpointView> breakpoints = session->breakpoints();
        if (index >= 0 && index < static_cast<int>(breakpoints.size())) {
            const BreakpointView& breakpoint =
                breakpoints[static_cast<std::size_t>(index)];
            text = breakpoint.has_line
                       ? breakpoint.file + ":" + std::to_string(breakpoint.line)
                       : hex_value(breakpoint.address,
                                   session->layout().address_bits);
            if (!breakpoint.enabled) {
                text += " (disabled)";
            }
            if (breakpoint.has_line && !line_breakpoint_resolved(breakpoint)) {
                text += " (unresolved)";
            }
        }
    } else if (panel == SurfacePanel::CallStack && program.loaded) {
        update_scroll(SurfacePanel::CallStack);
        const int offset = scroll_state(SurfacePanel::CallStack).offset;
        const int index = (event.y - (layout.call_stack.y + 28)) / row_height() +
                          offset;
        const std::vector<FrameView> frames = session->call_stack();
        if (index >= 0 && index < static_cast<int>(frames.size())) {
            const FrameView& frame = frames[static_cast<std::size_t>(index)];
            text = "frame " + std::to_string(index) + ": " +
                   (frame.function.empty() ? "(unknown)" : frame.function) +
                   " at " +
                   hex_value(frame.pc, session->layout().address_bits);
        }
    } else if (panel == SurfacePanel::Memory) {
        text = memory_map_view
                   ? "memory map: used/reserved bytes; ? = unmeasured"
                   : "memory bytes: type in ADDR to jump; PTR follows SP";
    }
    if (text.empty() && layout.toolbar.contains(event.x, event.y) &&
        event.x > layout.toolbar_clr.x - 320) {
        text = "instructions executed, elapsed time and rate since CLR";
    }

    if (!text.empty()) {
        const int tooltip_width =
            std::clamp(Canvas::text_width(text, FontRole::MonoSmall) + 12, 80, 480);
        const int x = std::clamp(event.x + 12, 0, std::max(0, width - tooltip_width));
        const int y = std::clamp(event.y + 18, 0, std::max(0, height - 24));
        tooltip_rect = Rect{x, y, tooltip_width, 20};
        tooltip_text = std::move(text);
        tooltip_visible = true;
    }
}

void DebuggerSurface::Impl::wheel(const platform::Event& event) {
    if (editor.open) {
        return;
    }
    if (chooser_shown()) {
        return;
    }
    if (build_error_open) {
        // The popup is modal: the wheel scrolls its own text, never the panels
        // that happen to sit behind the card.
        const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
        const int visible_lines =
            std::max(1, layout.build_error_content.height / line_step);
        const int max_scroll =
            std::max(0, build_error_line_count() - visible_lines);
        build_error_scroll = std::clamp(
            build_error_scroll - event.wheel * 3, 0, max_scroll);
        return;
    }
    const SurfacePanel panel = panel_at(event.x, event.y);
    if (panel == SurfacePanel::None) {
        return;
    }
    update_scroll(panel);
    ScrollState& state = scroll_state(panel);
    if (state.content <= state.visible) {
        return;
    }
    state.offset = ui::clamp_scroll(state.offset - event.wheel * 3, state.content,
                                state.visible);
    const int max_offset = std::max(0, state.content - state.visible);
    state.autoscroll = panel == SurfacePanel::Com && state.offset == max_offset;
    if (event.wheel > 0) {
        state.autoscroll = false;
    }
    if (panel == SurfacePanel::Disassembly && event.wheel != 0) {
        // A manual scroll stops following the PC; the next step re-enables it.
        state.autoscroll = false;
    }
}

bool DebuggerSurface::Impl::setting_reports_a_value(
    const SettingDescriptor& setting) const {
    if (!setting.read_only) {
        return true;
    }
    const auto found = settings_snapshot.values.find(setting.id);
    if (found == settings_snapshot.values.end()) {
        return true;
    }
    const SettingValue& value = found->second;
    if (std::get_if<bool>(&value) != nullptr) {
        // A capability boolean records a fact either way: kr216's video device
        // is reported absent, not unreported.
        return true;
    }
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return *integer != 0;
    }
    if (const auto* number = std::get_if<double>(&value)) {
        return *number != 0.0;
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return !text->empty();
    }
    if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        return !list->empty();
    }
    if (const auto* map =
            std::get_if<std::map<std::string, std::string>>(&value)) {
        return !map->empty();
    }
    return true;
}

bool DebuggerSurface::Impl::setting_matches_filter(
    const SettingDescriptor& setting) const {
    if (!setting_reports_a_value(setting)) {
        return false;
    }
    if (!settings_advanced && setting.advanced) {
        return false;
    }
    if (settings_search.empty()) {
        return true;
    }
    std::string haystack =
        setting.id + " " + setting.label + " " + setting.description;
    std::string search = settings_search;
    for (char& ch : haystack) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    for (char& ch : search) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return haystack.find(search) != std::string::npos;
}

std::vector<std::size_t>
DebuggerSurface::Impl::visible_group_indices() const {
    std::vector<std::size_t> result;
    for (std::size_t index = 0; index < settings_schema.groups.size(); ++index) {
        const SettingsGroup& group = settings_schema.groups[index];
        for (const SettingDescriptor& setting : settings_schema.settings) {
            if (setting.group == group.id && setting_matches_filter(setting)) {
                result.push_back(index);
                break;
            }
        }
    }
    return result;
}

void DebuggerSurface::Impl::select_first_visible_group() {
    const std::vector<std::size_t> groups = visible_group_indices();
    const bool selected_visible =
        std::find(groups.begin(), groups.end(),
                  static_cast<std::size_t>(settings_group)) != groups.end();
    if (!selected_visible) {
        settings_group = groups.empty() ? 0 : static_cast<int>(groups.front());
        settings_selected = 0;
    }
}

std::vector<const SettingDescriptor*>
DebuggerSurface::Impl::visible_settings() const {
    std::vector<const SettingDescriptor*> result;
    // A search spans every group; without one the dialog shows the selected
    // group. Either way a row has to pass the advanced/search filter.
    std::string group_id;
    if (settings_search.empty() && !settings_schema.groups.empty() &&
        settings_group >= 0 &&
        settings_group < static_cast<int>(settings_schema.groups.size())) {
        group_id = settings_schema.groups[
            static_cast<std::size_t>(settings_group)].id;
    }
    for (const SettingDescriptor& setting : settings_schema.settings) {
        if (!setting_matches_filter(setting)) {
            continue;
        }
        if (!group_id.empty() && setting.group != group_id) {
            continue;
        }
        result.push_back(&setting);
    }
    return result;
}

std::string DebuggerSurface::Impl::settings_target() const {
    const auto found = settings_snapshot.values.find(std::string(kTargetSettingId));
    if (found == settings_snapshot.values.end()) {
        return {};
    }
    const auto* target = std::get_if<std::string>(&found->second);
    return target == nullptr ? std::string{} : *target;
}

bool DebuggerSurface::Impl::target_is_authoritative() const {
    return program.loaded;
}

std::string DebuggerSurface::Impl::settings_target_role() const {
    if (!program.loaded) {
        // Nothing on screen has fixed the machine yet, so the selector really
        // chooses the next source build.
        return "next build";
    }
    return host->last_load_was_source() ? "source build" : "loaded image";
}

bool DebuggerSurface::Impl::setting_locked(
    const SettingDescriptor& setting) const {
    if (setting.read_only) {
        return true;
    }
    // The loaded program fixed the machine; the host drops a persisted target
    // that contradicts it, so an edit here would be a control nobody honours.
    return setting.id == kTargetSettingId && target_is_authoritative();
}

std::string DebuggerSurface::Impl::setting_display_text(
    const SettingDescriptor& setting) const {
    std::string text = setting_text(setting);
    if (setting.read_only) {
        text += " (read-only)";
    } else if (setting.id == kTargetSettingId) {
        text += " (" + settings_target_role() + ")";
    }
    return text;
}

void DebuggerSurface::Impl::draw_settings_legend(Canvas& canvas, int x, int y) {
    // The legend names the row badges and the red restart marker: the colours
    // match the row badges, so a user can read D/U/P and the star without
    // hovering a row. A star means the change needs a reload, never "modified".
    int cursor = x;
    const auto segment = [&canvas, &cursor, y](std::string_view text,
                                               Color color) {
        canvas.text(cursor, y, text, color, FontRole::MonoSmall);
        cursor += Canvas::text_width(text, FontRole::MonoSmall);
    };
    segment("D", ui::theme::kDim);
    segment(" default  ", ui::theme::kDim);
    segment("U", ui::theme::kAccent);
    segment(" user  ", ui::theme::kDim);
    segment("P", ui::theme::kAccent);
    segment(" project", ui::theme::kDim);

    const int restart_y = y + Canvas::text_height(FontRole::MonoSmall) + 3;
    cursor = x;
    canvas.text(cursor, restart_y, "*", ui::theme::kBad, FontRole::MonoSmall);
    cursor += Canvas::text_width("*", FontRole::MonoSmall);
    canvas.text(cursor, restart_y, " requires restart", ui::theme::kDim,
                FontRole::MonoSmall);
}

std::string DebuggerSurface::Impl::setting_text(
    const SettingDescriptor& setting) const {
    const auto found = settings_snapshot.values.find(setting.id);
    if (found == settings_snapshot.values.end()) {
        return "(default)";
    }
    if (setting.secret) {
        return "********";
    }
    const SettingValue& value = found->second;
    if (const auto* boolean = std::get_if<bool>(&value)) {
        return *boolean ? "on" : "off";
    }
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*integer) +
               (setting.unit.empty() ? "" : " " + setting.unit);
    }
    if (const auto* number = std::get_if<double>(&value)) {
        char buffer[32] = {};
        std::snprintf(buffer, sizeof(buffer), "%g", *number);
        return std::string(buffer) +
               (setting.unit.empty() ? "" : " " + setting.unit);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return text->empty() ? "(empty)" : *text;
    }
    if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        std::string text;
        for (const std::string& item : *list) {
            if (!text.empty()) text += ", ";
            text += item;
        }
        return text;
    }
    if (const auto* map =
            std::get_if<std::map<std::string, std::string>>(&value)) {
        return std::to_string(map->size()) + " entries";
    }
    return {};
}

void DebuggerSurface::Impl::open_settings() {
    settings_schema = host->settings_schema();
    settings_snapshot = host->settings_values();
    settings_group = 0;
    settings_selected = 0;
    settings_advanced = false;
    settings_search.clear();
    settings_search_focus = false;
    settings_editing = false;
    settings_buffer.clear();
    settings_error.clear();
    settings_open = true;
    // The first declared group can be empty (a retired setting's group) or
    // advanced-only while ADV is off, so start on the first group that actually
    // has a row.
    select_first_visible_group();
    popup = false;
    menu_open = false;
    source_state.menu = false;
    inspector_open = false;
}

void DebuggerSurface::Impl::close_settings() {
    settings_open = false;
    settings_editing = false;
    settings_buffer.clear();
    settings_error.clear();
}

void DebuggerSurface::Impl::apply_presentation_settings() {
    if (host == nullptr) {
        return;
    }
    const SettingsSnapshot live = host->settings_values();
    const auto integer = [&live](const char* id, int fallback) {
        const auto found = live.values.find(id);
        if (found == live.values.end()) {
            return fallback;
        }
        if (const auto* value = std::get_if<std::int64_t>(&found->second)) {
            return static_cast<int>(*value);
        }
        return fallback;
    };
    const auto text = [&live](const char* id, const std::string& fallback) {
        const auto found = live.values.find(id);
        if (found == live.values.end()) {
            return fallback;
        }
        if (const auto* value = std::get_if<std::string>(&found->second)) {
            return *value;
        }
        return fallback;
    };
    com_scrollback_limit = std::max(0, integer("ui.com_scrollback", 5000));
    com_input_cap = std::max(0, integer("ui.com_input_cap", 4096));
    video_popout_width = std::max(160, integer("ui.video_popout_width", 640));
    video_popout_height = std::max(120, integer("ui.video_popout_height", 480));
    video_fit = text("ui.video_fit", "fit") != "one-to-one";
    // Two independent presentation scales: `ui.font_scale` is the debugger's own
    // text (the surface and its panels), `ui.display_font_scale` is the guest
    // DISPLAY grid. The Canvas clamps to the same 50-200 range the descriptors
    // validate, so an out-of-range stored document cannot reach the rasterizer.
    const int display_scale =
        std::clamp(integer("ui.display_font_scale", 130), Canvas::kMinFontScale,
                   Canvas::kMaxFontScale);
    if (display_scale != Canvas::display_font_scale()) {
        // The offscreen display canvas is stale even if the cell snapshot is
        // unchanged: the cells are the same, the glyph metrics are not. Force a
        // rebuild/full repaint on the next DISPLAY render and re-present any
        // open pop-out.
        display_canvas_scale_dirty = true;
        display_present_pending = true;
    }
    Canvas::set_display_font_scale(display_scale);
    Canvas::set_font_scale(integer("ui.font_scale", 100));
}

void DebuggerSurface::Impl::apply_settings(bool reload) {
    SettingsApplyResult result =
        host->apply_settings(settings_snapshot, settings_layer);
    if (!result.ok) {
        // The dialog keeps the draft on screen; the complete validation text
        // goes to the same read-only popup a failed build uses, so every
        // rejected field is readable (and copyable) instead of one clipped line.
        settings_error = "apply failed";
        std::string text;
        for (const auto& [id, message] : result.errors) {
            if (!text.empty()) {
                text.push_back('\n');
            }
            text += id + ": " + message;
        }
        if (text.empty()) {
            text = "the settings were rejected by the active provider";
        }
        show_action_error("settings validation failed\n" + text, true,
                          "SETTINGS ERROR");
        return;
    }
    if (reload) {
        std::string error;
        if (!host->reload(error)) {
            // Apply & Reload rebuilds a source program (and a project's active
            // unit); a failure keeps the dialog and its changed settings
            // editable and opens the complete compiler/linker text in the
            // BUILD ERROR popup instead of a one-line inline status.
            settings_error = "reload failed";
            show_action_error(error.empty() ? "reload failed" : error, true);
            return;
        }
    }
    apply_presentation_settings();
    recompute_layout();
    // A successful apply supersedes the retained validation/rebuild failure, so
    // the toolbar's ERROR entry cannot reopen text the dialog has resolved.
    clear_build_error();
    close_settings();
}

void DebuggerSurface::Impl::settings_click(const platform::Event& event) {
    const Rect dialog = layout.settings_dialog;
    if (!dialog.contains(event.x, event.y)) {
        close_settings();
        return;
    }
    if (layout.settings_apply.contains(event.x, event.y)) {
        apply_settings(false);
        return;
    }
    if (layout.settings_apply_reload.contains(event.x, event.y)) {
        apply_settings(true);
        return;
    }
    if (layout.settings_cancel.contains(event.x, event.y)) {
        close_settings();
        return;
    }
    if (layout.settings_layer.contains(event.x, event.y)) {
        settings_layer = settings_layer == SettingsLayer::User
                             ? SettingsLayer::Project
                             : SettingsLayer::User;
        return;
    }
    if (layout.settings_advanced.contains(event.x, event.y)) {
        settings_advanced = !settings_advanced;
        settings_selected = 0;
        // ADV can hide the group whose rows were on screen; keep the list and
        // the rows consistent by selecting the first group that still has one.
        select_first_visible_group();
        return;
    }
    if (event.x < dialog.x + 220) {
        const int index = (event.y - (dialog.y + 40)) /
                          std::max(1, settings_group_height());
        const std::vector<std::size_t> groups = visible_group_indices();
        if (index >= 0 && index < static_cast<int>(groups.size())) {
            settings_group = static_cast<int>(groups[static_cast<std::size_t>(index)]);
            settings_selected = 0;
            settings_error.clear();
        }
        return;
    }
    const Rect search{dialog.x + 232, dialog.y + 36, dialog.width - 244, 20};
    if (search.contains(event.x, event.y)) {
        settings_search_focus = true;
        settings_editing = false;
        return;
    }
    const std::vector<const SettingDescriptor*> settings = visible_settings();
    const int index = (event.y - (dialog.y + 72)) / 24;
    if (index < 0 || index >= static_cast<int>(settings.size())) {
        return;
    }
    settings_selected = index;
    settings_error.clear();
    const SettingDescriptor& descriptor =
        *settings[static_cast<std::size_t>(index)];
    if (setting_locked(descriptor)) {
        // A fixed capability or the authoritative target still selects so its
        // description shows, but it does not toggle or edit.
        settings_search_focus = false;
        return;
    }
    settings_search_focus = false;
    if (descriptor.type == SettingType::Bool) {
        bool value = false;
        if (const auto found = settings_snapshot.values.find(descriptor.id);
            found != settings_snapshot.values.end()) {
            if (const auto* existing = std::get_if<bool>(&found->second)) {
                value = *existing;
            }
        }
        settings_snapshot.values[descriptor.id] = !value;
        settings_snapshot.origins[descriptor.id] =
            settings_layer == SettingsLayer::User ? SettingOrigin::User
                                                  : SettingOrigin::Project;
        return;
    }
    if (descriptor.type == SettingType::Enum) {
        std::string value = descriptor.choices.empty() ? "" : descriptor.choices[0];
        if (const auto found = settings_snapshot.values.find(descriptor.id);
            found != settings_snapshot.values.end()) {
            if (const auto* existing = std::get_if<std::string>(&found->second)) {
                value = *existing;
            }
        }
        if (!descriptor.choices.empty()) {
            const auto current =
                std::find(descriptor.choices.begin(), descriptor.choices.end(), value);
            const std::size_t next =
                current == descriptor.choices.end()
                    ? 0
                    : (static_cast<std::size_t>(current - descriptor.choices.begin()) +
                       1) % descriptor.choices.size();
            value = descriptor.choices[next];
        }
        settings_snapshot.values[descriptor.id] = value;
        settings_snapshot.origins[descriptor.id] =
            settings_layer == SettingsLayer::User ? SettingOrigin::User
                                                  : SettingOrigin::Project;
        return;
    }

    settings_editing = true;
    settings_buffer.clear();
    if (const auto found = settings_snapshot.values.find(descriptor.id);
        found != settings_snapshot.values.end()) {
        if (const auto* text = std::get_if<std::string>(&found->second)) {
            settings_buffer = *text;
        } else if (const auto* integer =
                       std::get_if<std::int64_t>(&found->second)) {
            settings_buffer = std::to_string(*integer);
        } else if (const auto* number = std::get_if<double>(&found->second)) {
            char buffer[32] = {};
            std::snprintf(buffer, sizeof(buffer), "%g", *number);
            settings_buffer = buffer;
        } else if (const auto* list =
                       std::get_if<std::vector<std::string>>(&found->second)) {
            for (const std::string& item : *list) {
                if (!settings_buffer.empty()) settings_buffer += ';';
                settings_buffer += item;
            }
        } else if (const auto* map =
                       std::get_if<std::map<std::string, std::string>>(
                           &found->second)) {
            for (const auto& [key, item] : *map) {
                if (!settings_buffer.empty()) settings_buffer += ';';
                settings_buffer += key + "=" + item;
            }
        }
    }
}

void DebuggerSurface::Impl::draw_video_preview(Canvas& canvas, Rect content) {
    const IVideoSource* source = session->video();
    if (source == nullptr) {
        canvas.text(content.x + 8, content.y + 8, "(no framebuffer)",
                    ui::theme::kDim, FontRole::MonoSmall);
        return;
    }
    FramebufferView frame;
    if (!source->frame(frame) || frame.width <= 0 || frame.height <= 0) {
        canvas.text(content.x + 8, content.y + 8, "(no frame)",
                    ui::theme::kDim, FontRole::MonoSmall);
        return;
    }
    const Rect fit = ui::fit_rect(frame.width, frame.height, content.width,
                                  content.height);
    const Rect target{content.x + fit.x, content.y + fit.y, fit.width, fit.height};
    if (target.empty()) {
        return;
    }
    for (int y = 0; y < target.height; ++y) {
        const int source_y = y * frame.height / target.height;
        const std::size_t row = static_cast<std::size_t>(source_y) *
                                static_cast<std::size_t>(frame.stride);
        for (int x = 0; x < target.width; ++x) {
            const int source_x = x * frame.width / target.width;
            const std::size_t offset =
                row + static_cast<std::size_t>(source_x) * 4U;
            if (offset + 3 >= frame.pixels.size()) {
                continue;
            }
            canvas.pixel(target.x + x, target.y + y,
                         Color{frame.pixels[offset + 2], frame.pixels[offset + 1],
                               frame.pixels[offset], 255});
        }
    }
    canvas.frame(target, ui::theme::kBorder);
}

bool DebuggerSurface::Impl::display_available() const {
    return session->text_display() != nullptr;
}

void DebuggerSurface::Impl::draw_com_panel(Canvas& canvas) {
    const Rect rect = layout.com;
    if (rect.empty()) {
        return;
    }
    const bool display_visible = display_available();
    const bool video_only =
        session->com_port() == nullptr && session->video() != nullptr;
    if (display_tab && display_visible) {
        draw_display_panel(canvas);
    } else if (!video_tab && !video_only) {
        // Build the console body once: draw_panel() takes the rows and derives
        // the scroll size from the same list, so a frame copies the scrollback
        // once instead of once per scroll/row-count query.
        const std::vector<std::string> lines = com_display_lines();
        draw_panel(canvas, rect, com_title(), com_status(), lines,
                   SurfacePanel::Com);
    } else {
        canvas.fill(rect, ui::theme::kPanel);
        canvas.frame(rect,
                     focus == SurfacePanel::Com ? ui::theme::kAccent
                                                : ui::theme::kBorder);
        canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                         ui::theme::kPanelHeaderHeight - 1},
                    ui::theme::kPanelAlt);
        canvas.text(rect.x + 8, rect.y + 5, "VIDEO", ui::theme::kAccent,
                    FontRole::UiBold);
        if (const IVideoSource* source = session->video(); source != nullptr) {
            FramebufferView frame;
            if (source->frame(frame)) {
                const std::string fit =
                    "fit " + std::to_string(frame.width) + "x" +
                    std::to_string(frame.height);
                canvas.text(layout.video_fit.x - 88, rect.y + 5,
                            clip(fit, 82, FontRole::MonoSmall),
                            ui::theme::kDim, FontRole::MonoSmall);
            }
        }
        draw_video_preview(canvas, layout.video_preview);
        if (video_guest_focus) {
            canvas.fill(Rect{rect.x + 60, rect.y + 10, 5, 5},
                        kRunGreen);
        }
    }
    if (display_visible) {
        draw_small_button(canvas, layout.video_tab_display, "DISPLAY",
                          display_tab ? ui::theme::kAccent : ui::theme::kDim,
                          display_tab ? ui::theme::kAccent
                                      : ui::theme::kBorder);
    }
    if (session->com_port() != nullptr) {
        draw_small_button(canvas, layout.video_tab_com, "COM1",
                          !video_tab && !display_tab ? ui::theme::kAccent
                                                     : ui::theme::kDim,
                          !video_tab && !display_tab ? ui::theme::kAccent
                                                     : ui::theme::kBorder);
    }
    if (session->video() != nullptr) {
        draw_small_button(canvas, layout.video_tab_video, "VIDEO",
                          video_tab ? ui::theme::kAccent : ui::theme::kDim,
                          video_tab ? ui::theme::kAccent : ui::theme::kBorder);
        if (video_tab || video_only) {
            draw_small_button(canvas, layout.video_fit, video_fit ? "FIT" : "1:1",
                              ui::theme::kText, ui::theme::kBorder);
        }
    }
    const bool active_popped =
        display_tab && display_visible ? display_popped : video_popped;
    draw_small_button(canvas, layout.video_pop_out,
                      active_popped ? "CLOSE" : "POP OUT", ui::theme::kText,
                      ui::theme::kBorder);
}

void DebuggerSurface::Impl::draw_display_panel(Canvas& canvas) {
    const Rect rect = layout.com;
    canvas.fill(rect, ui::theme::kPanel);
    canvas.frame(rect,
                 focus == SurfacePanel::Com ? ui::theme::kAccent
                                            : ui::theme::kBorder);
    canvas.fill(Rect{rect.x + 1, rect.y + 1, rect.width - 2,
                     ui::theme::kPanelHeaderHeight - 1},
                ui::theme::kPanelAlt);
    canvas.text(rect.x + 8, rect.y + 5, "DISPLAY", ui::theme::kAccent,
                FontRole::UiBold);
    if (ITextDisplay* source = session->text_display(); source != nullptr) {
        TextDisplayView view;
        if (source->frame(view)) {
            const std::string label =
                std::to_string(view.cols) + "x" + std::to_string(view.rows);
            canvas.text(layout.video_pop_out.x - 70, rect.y + 5,
                        clip(label, 60, FontRole::MonoSmall), ui::theme::kDim,
                        FontRole::MonoSmall);
        }
    }
    draw_display_preview(canvas, layout.display_preview);
    if (display_guest_focus) {
        canvas.fill(Rect{rect.x + 60, rect.y + 10, 5, 5}, kRunGreen);
    }
}

void DebuggerSurface::Impl::refresh_display_canvas(const TextDisplayView& view) {
    const std::size_t count =
        static_cast<std::size_t>(view.rows) * static_cast<std::size_t>(view.cols);
    if (view.rows <= 0 || view.cols <= 0 || view.cells.size() < count) {
        return;
    }
    const ui::DisplayDiff diff =
        ui::diff_display_snapshot(display_rows, display_cols, display_cells,
                                  display_cursor, view);
    const bool rescale = display_canvas_scale_dirty;
    if (!diff.changed && !rescale) {
        return;
    }
    display_present_pending = true;

    display_rows = view.rows;
    display_cols = view.cols;
    display_cells.assign(view.cells.begin(),
                         view.cells.begin() + static_cast<std::ptrdiff_t>(count));
    display_cursor = view.cursor;
    display_snapshot_valid = true;
    display_canvas_scale_dirty = false;

    const int cell_width = display_cell_width();
    const int cell_height = display_cell_height();
    const int natural_width = view.cols * cell_width;
    const int natural_height = view.rows * cell_height;
    const bool geometry =
        rescale || diff.geometry_changed || !display_canvas ||
        display_canvas->width() != natural_width ||
        display_canvas->height() != natural_height;
    if (geometry) {
        display_canvas = std::make_unique<Canvas>(natural_width, natural_height);
        display_canvas->clear(Color{0, 0, 0, 255});
        // The pop-out tracks the guest grid: a set_grid from the program (or a
        // display-font-scale change) changes the natural client size. Without
        // this the presenter would merely stretch the new frame into the old
        // window, so the window appeared not to resize.
        if (display_popped && display_window && display_window->valid()) {
            display_window->set_resize_unit(cell_width, cell_height);
            const ITextDisplay* display = session->text_display();
            const bool locked =
                display != nullptr && display->grid_locked();
            display_window->set_resizable(!locked);
            display_window->set_aspect_locked(locked);
            display_window->resize_client(natural_width, natural_height);
        }
    }

    const auto draw_code = [&](int x, int y, std::uint16_t code, Color color) {
        if (display_code_printable(code)) {
            display_canvas->text(x, y,
                                 std::string(1, static_cast<char>(code)), color,
                                 FontRole::MonoSmall, 1, FontScope::Display);
        }
    };
    // Normal cell: the background block and the glyph in the foreground colour.
    const auto draw_cell = [&](std::size_t index) {
        const int col = static_cast<int>(
            index % static_cast<std::size_t>(view.cols));
        const int row = static_cast<int>(
            index / static_cast<std::size_t>(view.cols));
        const TextCell& cell = display_cells[index];
        const int x = col * cell_width;
        const int y = row * cell_height;
        display_canvas->fill(Rect{x, y, cell_width, cell_height},
                             unpack_color(cell.background));
        draw_code(x, y, cell.code, unpack_color(cell.foreground));
    };
    // Cursor cell: an inverse block, the glyph in the background colour.
    const auto draw_cursor = [&](std::size_t index) {
        const int col = static_cast<int>(
            index % static_cast<std::size_t>(view.cols));
        const int row = static_cast<int>(
            index / static_cast<std::size_t>(view.cols));
        const TextCell& cell = display_cells[index];
        const int x = col * cell_width;
        const int y = row * cell_height;
        display_canvas->fill(Rect{x, y, cell_width, cell_height},
                             unpack_color(cell.foreground));
        draw_code(x, y, cell.code, unpack_color(cell.background));
    };
    std::size_t cursor_index = 0;
    const bool cursor_visible =
        view.cursor.visible &&
        ui::display_cursor_index(view.rows, view.cols, view.cursor, cursor_index);

    if (geometry) {
        for (std::size_t index = 0; index < count; ++index) {
            draw_cell(index);
        }
        if (cursor_visible) {
            draw_cursor(cursor_index);
        }
        return;
    }
    // Only the changed cells, plus the old and new cursor cells, are repainted.
    // The diff lists the previous cursor cell so an old inverse block is cleared.
    for (std::size_t index : diff.cells) {
        if (cursor_visible && index == cursor_index) {
            draw_cursor(index);
        } else {
            draw_cell(index);
        }
    }
}

void DebuggerSurface::Impl::draw_display_preview(Canvas& canvas, Rect content) {
    if (content.empty()) {
        return;
    }
    canvas.fill(content, ui::theme::kBackground);
    ITextDisplay* source = session->text_display();
    TextDisplayView view;
    if (source == nullptr || !source->frame(view) || view.rows <= 0 ||
        view.cols <= 0 ||
        view.cells.size() < static_cast<std::size_t>(view.rows) *
                                static_cast<std::size_t>(view.cols)) {
        canvas.text(content.x + 8, content.y + 8, "(no display)",
                    ui::theme::kDim, FontRole::MonoSmall);
        return;
    }
    refresh_display_canvas(view);
    if (!display_canvas || display_canvas->width() <= 0 ||
        display_canvas->height() <= 0) {
        return;
    }
    const Rect fit =
        ui::fit_rect(display_canvas->width(), display_canvas->height(),
                     std::max(1, content.width - 2), std::max(1, content.height - 2));
    const Rect target{content.x + 1 + fit.x, content.y + 1 + fit.y, fit.width,
                      fit.height};
    if (target.empty()) {
        return;
    }
    for (int y = 0; y < target.height; ++y) {
        const int source_y = y * display_canvas->height() / target.height;
        for (int x = 0; x < target.width; ++x) {
            const int source_x = x * display_canvas->width() / target.width;
            canvas.pixel(target.x + x, target.y + y,
                         unpack_color(display_canvas->pixel_at(source_x, source_y)));
        }
    }
    canvas.frame(target, ui::theme::kBorder);
}

void DebuggerSurface::Impl::present_display_window() {
    if (!display_window || !display_window->valid() || !display_canvas) {
        return;
    }
    const int frame_width = display_canvas->width();
    const int frame_height = display_canvas->height();
    if (frame_width <= 0 || frame_height <= 0) {
        return;
    }
    display_frame_bytes.resize(static_cast<std::size_t>(frame_width) *
                               static_cast<std::size_t>(frame_height) * 4U);
    for (int y = 0; y < frame_height; ++y) {
        for (int x = 0; x < frame_width; ++x) {
            const std::uint32_t packed = display_canvas->pixel_at(x, y);
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(frame_width) +
                 static_cast<std::size_t>(x)) * 4U;
            display_frame_bytes[offset + 0] =
                static_cast<std::uint8_t>(packed & 0xFFU);
            display_frame_bytes[offset + 1] =
                static_cast<std::uint8_t>((packed >> 8) & 0xFFU);
            display_frame_bytes[offset + 2] =
                static_cast<std::uint8_t>((packed >> 16) & 0xFFU);
            display_frame_bytes[offset + 3] = 255;
        }
    }
    FramebufferView frame;
    frame.width = frame_width;
    frame.height = frame_height;
    frame.stride = frame_width * 4;
    frame.pixels = std::span<const std::uint8_t>(display_frame_bytes);
    display_window->present(frame, true);
    display_present_pending = false;
}


void DebuggerSurface::Impl::draw_settings(Canvas& canvas) {
    if (!settings_open) {
        return;
    }
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect dialog = layout.settings_dialog;
    canvas.fill(dialog, ui::theme::kPanel);
    canvas.frame(dialog, ui::theme::kAccent);
    canvas.fill(Rect{dialog.x + 1, dialog.y + 1, dialog.width - 2, 28},
                ui::theme::kPanelAlt);
    canvas.text(dialog.x + 12, dialog.y + 6,
                "SETTINGS  v" + std::to_string(settings_schema.version),
                ui::theme::kAccent, FontRole::UiBold);
    // The one target selector names the machine a loaded program fixed, or the
    // next source build's target before a load. The target row spells the same
    // role out beside its value.
    const std::string target = settings_target();
    if (!target.empty()) {
        const std::string header =
            "target: " + target + " (" + settings_target_role() + ")";
        canvas.text(dialog.x + dialog.width - 12 -
                        Canvas::text_width(header, FontRole::MonoSmall),
                    dialog.y + 8, header, ui::theme::kDim, FontRole::MonoSmall);
    }

    const int footer_top =
        dialog.y + dialog.height - settings_button_height() - 18;
    const int text_step = Canvas::text_height(FontRole::MonoSmall) + 2;
    // The legend explains the row badges above the description/error lines, and
    // the group list stops above it so neither overlaps at the smallest dialog.
    const int legend_y = footer_top - text_step * 4;
    const int group_bottom = legend_y - 8;

    const std::vector<std::size_t> groups = visible_group_indices();
    for (std::size_t row = 0; row < groups.size(); ++row) {
        const std::size_t index = groups[row];
        const SettingsGroup& group = settings_schema.groups[index];
        const int y = dialog.y + 40 + static_cast<int>(row) * 22;
        if (y + settings_group_height() > group_bottom) {
            break;
        }
        if (static_cast<int>(index) == settings_group) {
            canvas.fill(Rect{dialog.x + 1, y - 2, 218, 20},
                        ui::theme::kPanelAlt);
        }
        canvas.text(dialog.x + 10, y, clip(group.label, 200, FontRole::MonoSmall),
                    static_cast<int>(index) == settings_group
                        ? ui::theme::kText
                        : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    draw_settings_legend(canvas, dialog.x + 10, legend_y);
    canvas.fill(Rect{dialog.x + 220, dialog.y + 30, 1, dialog.height - 64},
                ui::theme::kBorder);

    const Rect search{dialog.x + 232, dialog.y + 36, dialog.width - 244, 20};
    canvas.fill(search, ui::theme::kPanelAlt);
    canvas.frame(search, ui::theme::kBorder);
    const std::string search_text =
        settings_search.empty() ? "search"
                                : settings_search + (settings_search_focus ? "_" : "");
    canvas.text(search.x + 6, search.y + 3,
                clip(search_text, search.width - 12, FontRole::MonoSmall),
                settings_search.empty() ? ui::theme::kDim : ui::theme::kText,
                FontRole::MonoSmall);

    const std::vector<const SettingDescriptor*> settings = visible_settings();
    const int row_step = settings_row_height();
    int y = dialog.y + 72;
    for (std::size_t index = 0; index < settings.size(); ++index) {
        if (y + row_step > footer_top - 30) {
            break;
        }
        const SettingDescriptor& setting = *settings[index];
        if (static_cast<int>(index) == settings_selected) {
            canvas.fill(Rect{dialog.x + 224, y - 2, dialog.width - 232, row_step},
                        ui::theme::kPanelAlt);
        }
        canvas.text(dialog.x + 232, y,
                    clip(setting.label, 300, FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        const bool is_editing = settings_editing && static_cast<int>(index) == settings_selected;
        const std::string value =
            is_editing ? settings_buffer + "_" : setting_display_text(setting);
        canvas.text(dialog.x + 560, y,
                    clip(value, dialog.width - 660, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
        const auto origin = settings_snapshot.origins.find(setting.id);
        const SettingOrigin source =
            origin == settings_snapshot.origins.end() ? SettingOrigin::Default
                                                      : origin->second;
        const char badge = source == SettingOrigin::User
                               ? 'U'
                               : source == SettingOrigin::Project ? 'P' : 'D';
        canvas.text(dialog.x + dialog.width - 70, y, std::string(1, badge),
                    source == SettingOrigin::Default ? ui::theme::kDim
                                                     : ui::theme::kAccent,
                    FontRole::MonoSmall);
        if (setting.requires_restart) {
            canvas.text(dialog.x + dialog.width - 38, y, "*", ui::theme::kBad,
                        FontRole::MonoSmall);
        }
        y += row_step;
    }
    if (settings.empty()) {
        canvas.text(dialog.x + 232, dialog.y + 76, "(no settings)",
                    ui::theme::kDim, FontRole::MonoSmall);
    }

    if (!settings_error.empty()) {
        canvas.text(dialog.x + 12, footer_top - text_step * 2,
                    clip(settings_error, dialog.width - 24, FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    }
    if (settings_selected >= 0 &&
        settings_selected < static_cast<int>(settings.size())) {
        const SettingDescriptor& selected =
            *settings[static_cast<std::size_t>(settings_selected)];
        canvas.text(dialog.x + 12, footer_top - text_step,
                    clip(selected.description, dialog.width - 24,
                         FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_small_button(canvas, layout.settings_layer,
                      settings_layer == SettingsLayer::User ? "SAVE: USER"
                                                           : "SAVE: PROJ",
                      ui::theme::kText, ui::theme::kBorder);
    draw_small_button(canvas, layout.settings_advanced,
                      settings_advanced ? "ADV: ON" : "ADV: OFF",
                      settings_advanced ? ui::theme::kAccent : ui::theme::kText,
                      settings_advanced ? ui::theme::kAccent : ui::theme::kBorder);
    draw_small_button(canvas, layout.settings_apply, "APPLY", ui::theme::kText,
                      ui::theme::kBorder);
    draw_small_button(canvas, layout.settings_apply_reload, "APPLY & RELOAD",
                      ui::theme::kAccent, ui::theme::kAccent);
    draw_small_button(canvas, layout.settings_cancel, "CANCEL", ui::theme::kText,
                      ui::theme::kBorder);
}


bool DebuggerSurface::Impl::settings_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        if (settings_editing) {
            settings_editing = false;
            settings_buffer.clear();
            settings_error.clear();
        } else if (settings_search_focus) {
            settings_search_focus = false;
            settings_search.clear();
        } else {
            close_settings();
        }
        return true;
    }
    const std::vector<const SettingDescriptor*> settings = visible_settings();
    if (settings_editing && settings_selected >= 0 &&
        settings_selected < static_cast<int>(settings.size())) {
        const SettingDescriptor& descriptor =
            *settings[static_cast<std::size_t>(settings_selected)];
        if (event.key == platform::key::Enter) {
            SettingValue value;
            bool valid = true;
            std::string error;
            switch (descriptor.type) {
            case SettingType::Int: {
                char* end = nullptr;
                const long long parsed =
                    std::strtoll(settings_buffer.c_str(), &end, 10);
                valid = end != nullptr && *end == '\0';
                if (valid && descriptor.has_range &&
                    (static_cast<double>(parsed) < descriptor.min ||
                     static_cast<double>(parsed) > descriptor.max)) {
                    valid = false;
                    error = "out of range";
                }
                value = static_cast<std::int64_t>(parsed);
                break;
            }
            case SettingType::Float: {
                char* end = nullptr;
                const double parsed = std::strtod(settings_buffer.c_str(), &end);
                valid = end != nullptr && *end == '\0';
                if (valid && descriptor.has_range &&
                    (parsed < descriptor.min || parsed > descriptor.max)) {
                    valid = false;
                    error = "out of range";
                }
                value = parsed;
                break;
            }
            case SettingType::String:
            case SettingType::Path:
                value = settings_buffer;
                break;
            case SettingType::Enum:
                valid = std::find(descriptor.choices.begin(),
                                  descriptor.choices.end(),
                                  settings_buffer) != descriptor.choices.end();
                if (!valid) {
                    error = "not one of the choices";
                }
                value = settings_buffer;
                break;
            case SettingType::StringList: {
                std::vector<std::string> list;
                std::string item;
                for (char ch : settings_buffer) {
                    if (ch == ';') {
                        if (!item.empty()) list.push_back(item);
                        item.clear();
                    } else {
                        item.push_back(ch);
                    }
                }
                if (!item.empty()) list.push_back(item);
                value = std::move(list);
                break;
            }
            case SettingType::StringMap: {
                std::map<std::string, std::string> map;
                std::string item;
                for (char ch : settings_buffer) {
                    if (ch == ';') {
                        const std::size_t split = item.find('=');
                        if (split != std::string::npos) {
                            map[item.substr(0, split)] = item.substr(split + 1);
                        }
                        item.clear();
                    } else {
                        item.push_back(ch);
                    }
                }
                if (!item.empty()) {
                    const std::size_t split = item.find('=');
                    if (split != std::string::npos) {
                        map[item.substr(0, split)] = item.substr(split + 1);
                    }
                }
                value = std::move(map);
                break;
            }
            case SettingType::Bool:
                value = settings_buffer == "1" || settings_buffer == "true";
                break;
            }
            if (!valid) {
                settings_error = error.empty() ? "invalid value" : error;
                return true;
            }
            settings_snapshot.values[descriptor.id] = std::move(value);
            settings_snapshot.origins[descriptor.id] =
                settings_layer == SettingsLayer::User ? SettingOrigin::User
                                                      : SettingOrigin::Project;
            settings_editing = false;
            settings_buffer.clear();
            settings_error.clear();
            return true;
        }
        if (event.key == platform::key::Backspace) {
            if (!settings_buffer.empty()) {
                settings_buffer.pop_back();
            }
            return true;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 32 && character < 127) {
            settings_buffer.push_back(static_cast<char>(character));
        }
        return true;
    }
    if (settings_search_focus) {
        if (event.key == platform::key::Backspace) {
            if (!settings_search.empty()) {
                settings_search.pop_back();
            }
            return true;
        }
        if (event.key == platform::key::Enter) {
            settings_search_focus = false;
            return true;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 32 && character < 127) {
            settings_search.push_back(static_cast<char>(character));
        }
        return true;
    }
    if (event.key == platform::key::Delete && settings_selected >= 0 &&
        settings_selected < static_cast<int>(settings.size())) {
        const SettingDescriptor& descriptor =
            *settings[static_cast<std::size_t>(settings_selected)];
        if (setting_locked(descriptor)) {
            // Delete clears an override; a fixed capability or the target the
            // loaded program fixed has no override to clear.
            return true;
        }
        settings_snapshot.values.erase(descriptor.id);
        settings_snapshot.origins[descriptor.id] = SettingOrigin::Default;
        settings_error = "cleared override";
        return true;
    }
    return true;
}


bool DebuggerSurface::Impl::key_down(const platform::Event& event) {
    if (load_confirm.visible) {
        return project_load_confirm_key(event);
    }
    if (editor.open) {
        return project_editor_key(event);
    }
    if (wizard.open) {
        return wizard_key(event);
    }
    if (chooser_shown()) {
        return chooser_key(event);
    }
    // The read-only error popup is drawn above the settings dialog (a failed
    // Settings Apply & Reload opens it there), so it also owns the keyboard:
    // Escape closes the popup and returns to the still-editable dialog.
    if (build_error_open) {
        return build_error_key(event);
    }
    if (settings_open) {
        return settings_key(event);
    }
    if (memory_edit_byte != static_cast<std::uint64_t>(-1) &&
        focus == SurfacePanel::Memory) {
        if (event.key == platform::key::Escape) {
            memory_edit_byte = static_cast<std::uint64_t>(-1);
            memory_byte_buffer.clear();
            return true;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 0 && character < 128 &&
            std::isxdigit(static_cast<unsigned char>(character)) != 0) {
            memory_byte_buffer.push_back(static_cast<char>(
                std::toupper(static_cast<unsigned char>(character))));
            if (memory_byte_buffer.size() == 2) {
                const std::uint8_t value = static_cast<std::uint8_t>(
                    std::strtoul(memory_byte_buffer.c_str(), nullptr, 16));
                session->write_memory(memory_edit_byte,
                                      std::span<const std::uint8_t>{&value, 1});
                memory_edit_byte = static_cast<std::uint64_t>(-1);
                memory_byte_buffer.clear();
            }
        }
        return true;
    }
    if (state_edit.active) {
        if (event.key == platform::key::Escape) {
            state_edit.active = false;
            state_edit.buffer.clear();
            return true;
        }
        if (event.key == platform::key::Enter) {
            std::uint64_t bits = 0;
            bool valid = !state_edit.buffer.empty();
            char* end = nullptr;
            if (valid) {
                switch (state_edit.format) {
                case ValueFormat::Hex:
                    bits = std::strtoull(state_edit.buffer.c_str(), &end, 16);
                    break;
                case ValueFormat::Unsigned:
                    bits = std::strtoull(state_edit.buffer.c_str(), &end, 10);
                    break;
                case ValueFormat::Signed:
                    bits = static_cast<std::uint64_t>(
                        std::strtoll(state_edit.buffer.c_str(), &end, 10));
                    break;
                case ValueFormat::Float32: {
                    const float value = std::strtof(state_edit.buffer.c_str(), &end);
                    bits = std::bit_cast<std::uint32_t>(value);
                    break;
                }
                case ValueFormat::Float64: {
                    const double value = std::strtod(state_edit.buffer.c_str(), &end);
                    bits = std::bit_cast<std::uint64_t>(value);
                    break;
                }
                case ValueFormat::Char:
                    bits = static_cast<unsigned char>(state_edit.buffer.front());
                    end = const_cast<char*>(state_edit.buffer.c_str()) +
                          state_edit.buffer.size();
                    break;
                case ValueFormat::Bool:
                    bits = state_edit.buffer == "1" || state_edit.buffer == "true";
                    end = const_cast<char*>(state_edit.buffer.c_str()) +
                          state_edit.buffer.size();
                    break;
                }
                valid = end != nullptr && *end == '\0';
            }
            if (valid) {
                session->write_value(state_edit.group, state_edit.index,
                                     ScalarValue{bits, state_edit.bits});
            }
            state_edit.active = false;
            state_edit.buffer.clear();
            return true;
        }
        if (event.key == platform::key::Backspace) {
            if (!state_edit.buffer.empty()) {
                state_edit.buffer.pop_back();
            }
            return true;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 32 && character < 127) {
            state_edit.buffer.push_back(
                static_cast<char>(std::toupper(character)));
        }
        return true;
    }
    if (editing) {
        if (event.key == platform::key::Escape) {
            editing = false;
            edit_buffer.clear();
            return true;
        }
        if (event.key == platform::key::Enter) {
            if (!edit_buffer.empty()) {
                char* end = nullptr;
                const unsigned long long value =
                    std::strtoull(edit_buffer.c_str(), &end, 16);
                if (end != nullptr && *end == '\0') {
                    memory_base = value;
                    scroll_state(SurfacePanel::Memory).offset = 0;
                    clamp_scrolls();
                }
            }
            editing = false;
            edit_buffer.clear();
            return true;
        }
        if (event.key == platform::key::Backspace) {
            if (!edit_buffer.empty()) {
                edit_buffer.pop_back();
            }
            return true;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 0 && character < 128 &&
            std::isxdigit(static_cast<unsigned char>(character)) != 0) {
            edit_buffer.push_back(static_cast<char>(
                std::toupper(static_cast<unsigned char>(character))));
        }
        return true;
    }
    if (menu_open) {
        if (event.key == platform::key::Escape) {
            menu_open = false;
            return true;
        }
        return true;
    }
    // A focused DISPLAY owns printable and editing keys: the device panel is the
    // keyboard target while it has focus (hover or click, the surface's normal
    // rule) or after a click gave the terminal guest focus. The function keys stay
    // with the debugger, so stepping and run/pause work while the terminal is
    // focused; every other key is guest input, never a letter shortcut.
    if (display_tab && display_available() &&
        (display_guest_focus || focus == SurfacePanel::Com)) {
        switch (event.key) {
        case platform::key::F5:
        case platform::key::F6:
        case platform::key::F9:
        case platform::key::F10:
        case platform::key::F11:
            break;
        default:
            return handle_display_key(event);
        }
    }
    switch (event.key) {
    case platform::key::Escape:
        if (popup) {
            popup = false;
        } else if (focus != SurfacePanel::None) {
            focus = SurfacePanel::None;
        } else {
            return false;
        }
        return true;
    case platform::key::Enter:
        if (focus == SurfacePanel::Memory) {
            // The address editor belongs to the hexadecimal dump. In the MAP
            // view Enter switches back to the dump before editing.
            memory_map_view = false;
            editing = true;
            edit_buffer.clear();
        } else if (focus == SurfacePanel::Com && session->com_port() != nullptr && !video_tab) {
            enqueue_com_input(0x0A);
        }
        return true;
    case platform::key::Backspace:
        if (focus == SurfacePanel::Com && session->com_port() != nullptr && !video_tab) {
            enqueue_com_input(0x7F);
        }
        return true;
    case platform::key::Up:
    case platform::key::Down:
        if (focus == SurfacePanel::Source ||
            focus == SurfacePanel::Disassembly) {
            update_scroll(focus);
            ScrollState& state = scroll_state(focus);
            const int delta = event.key == platform::key::Up ? -1 : 1;
            state.offset = ui::clamp_scroll(state.offset + delta, state.content,
                                            state.visible);
            state.autoscroll = false;
        }
        // A key event must be consumed: a false return means "quit" to the
        // window loop, so unhandled arrows would close the debugger.
        return true;
    case platform::key::PageUp:
    case platform::key::PageDown: {
        if (focus == SurfacePanel::Memory) {
            if (memory_map_view) {
                // The MAP view scrolls its span rows; there is no start address
                // to step.
                update_scroll(SurfacePanel::Memory);
                ScrollState& state = scroll_state(SurfacePanel::Memory);
                const int page = std::max(1, state.visible * 4 / 5);
                const int delta =
                    event.key == platform::key::PageUp ? -page : page;
                state.offset = ui::clamp_scroll(state.offset + delta,
                                                state.content, state.visible);
                state.autoscroll = false;
            } else if (event.key == platform::key::PageUp) {
                memory_base = memory_base >= 32 ? memory_base - 32 : 0;
                scroll_state(SurfacePanel::Memory).offset = 0;
            } else {
                memory_base += 32;
                scroll_state(SurfacePanel::Memory).offset = 0;
            }
            return true;
        }
        if (focus == SurfacePanel::Source ||
            focus == SurfacePanel::Disassembly) {
            update_scroll(focus);
            ScrollState& state = scroll_state(focus);
            // One page is 80% of the visible rows, at least one row.
            const int page = std::max(1, state.visible * 4 / 5);
            const int delta =
                event.key == platform::key::PageUp ? -page : page;
            state.offset = ui::clamp_scroll(state.offset + delta, state.content,
                                            state.visible);
            state.autoscroll = false;
        }
        // Consume the key even outside the scrollable panels; see Up/Down.
        return true;
    }
    case platform::key::F5:
        running = !running;
        if (running) {
            begin_run();
        } else {
            session->pause();
        }
        return true;
    case platform::key::F6:
        running = false;
        session->pause();
        return true;
    case platform::key::F9:
        toggle_current_line_breakpoint();
        return true;
    case platform::key::F10:
        step_and_note(focus == SurfacePanel::Disassembly
                          ? StepMode::InstructionOver
                          : StepMode::LineOver);
        running = false;
        return true;
    case platform::key::F11:
        // Source-level by default; Shift+F11 steps out. Focusing the
        // disassembly pane makes F10/F11 instruction steps.
        running = false;
        session->resume_over_current_breakpoint();
        if (focus == SurfacePanel::Disassembly) {
            note_stop(session->step(event.shift ? StepMode::InstructionOut
                                                : StepMode::Instruction));
        } else {
            note_stop(session->step(event.shift ? StepMode::LineOut
                                                : StepMode::LineIn));
        }
        return true;
    default:
        break;
    }
    const int character = event_character(event);
    // Ctrl-V paste: the presenters set `control` when they can (SDL2 and the
    // test driver); WM_CHAR for Ctrl+V arrives as the SYN control character with
    // no modifier flags, so that code is the Windows fallback.
    const bool paste = is_letter(character, 'V') && event.control;
    if (focus == SurfacePanel::Com && session->com_port() != nullptr &&
        !(video_tab && video_guest_focus)) {
        if (paste || character == 0x16) {
            const std::string text = host->clipboard_text();
            for (std::size_t index = 0; index < text.size(); ++index) {
                const char ch = text[index];
                if (ch == '\r') {
                    if (index + 1 < text.size() && text[index + 1] == '\n') {
                        continue;
                    }
                    enqueue_com_input(0x0A);
                } else {
                    enqueue_com_input(static_cast<std::uint8_t>(ch));
                }
            }
            return true;
        }
        if (character >= 32 && character < 127) {
            enqueue_com_input(static_cast<std::uint8_t>(character));
            return true;
        }
    }
    // The video preview owns the keyboard while it has guest focus: a character
    // typed there is guest input for the text display when the target has one,
    // never one of the debugger's letter shortcuts. A target with only a
    // framebuffer and COM keeps the old consume-without-forwarding behaviour.
    if (video_tab && video_guest_focus) {
        if (session->text_display() != nullptr) {
            return handle_display_key(event);
        }
        return true;
    }
    if (is_letter(character, 'R')) {
        running = false;
        std::string error;
        if (!session->restart(error) && !error.empty()) {
            host->show_error(error);
        }
        return true;
    }
    return true;
}

// A key typed into the popped-out video window. The debugger function keys keep
// working there and are passed through unchanged so Shift and Ctrl reach the
// same handlers as in the main window (PLAN.md §6.2). Character input belongs to
// the guest: the text display is stdin when the target has one, otherwise the
// video window's character input goes to the COM queue.
void DebuggerSurface::Impl::forward_video_key(const platform::Event& event) {
    if (session->text_display() != nullptr) {
        forward_display_key(event);
        return;
    }
    switch (event.key) {
    case platform::key::F5:
    case platform::key::F6:
    case platform::key::F9:
    case platform::key::F10:
    case platform::key::F11:
        key_down(event);
        return;
    default:
        break;
    }
    if (event.key != 0 || !video_guest_focus || session->com_port() == nullptr) {
        return;
    }
    const int character = event_character(event);
    if (character >= 32 && character < 127) {
        enqueue_com_input(static_cast<std::uint8_t>(character));
    }
}

Point DebuggerSurface::Impl::display_cell_size() const {
    return Point{display_cell_width(), display_cell_height()};
}

// The natural client size of the DISPLAY pop-out: the whole grid at the current
// display cell metrics, with the same floors the surface has always used before
// the first frame has been rendered (or with no grid at all).
Point DebuggerSurface::Impl::display_popout_size() const {
    if (display_rows > 0 && display_cols > 0) {
        return Point{std::max(320, display_cols * display_cell_width()),
                     std::max(240, display_rows * display_cell_height())};
    }
    return Point{640, 480};
}

bool DebuggerSurface::Impl::display_cell_at(int x, int y, int& row,
                                            int& col) const {
    ITextDisplay* source = session->text_display();
    TextDisplayView view;
    if (source == nullptr || !source->frame(view) || view.rows <= 0 ||
        view.cols <= 0) {
        return false;
    }
    const Rect content = layout.display_preview;
    if (content.empty()) {
        return false;
    }
    const int natural_width = view.cols * display_cell_width();
    const int natural_height = view.rows * display_cell_height();
    const Rect fit = ui::fit_rect(natural_width, natural_height,
                                  std::max(1, content.width - 2),
                                  std::max(1, content.height - 2));
    const Rect target{content.x + 1 + fit.x, content.y + 1 + fit.y, fit.width,
                      fit.height};
    if (target.empty() || !target.contains(x, y)) {
        return false;
    }
    const int source_x = (x - target.x) * natural_width / target.width;
    const int source_y = (y - target.y) * natural_height / target.height;
    row = std::clamp(source_y / display_cell_height(), 0, view.rows - 1);
    col = std::clamp(source_x / display_cell_width(), 0, view.cols - 1);
    return true;
}

// Keys with display guest focus. Function keys are handled by the debugger
// before this is called; everything else is guest input and is consumed so a
// single-letter debugger shortcut can never reach the VM (PLAN.md §6.2).
bool DebuggerSurface::Impl::handle_display_key(const platform::Event& event) {
    ITextDisplay* display = session->text_display();
    if (display == nullptr) {
        return false;
    }
    switch (event.key) {
    case platform::key::Escape:
        display->send_key(static_cast<int>(TextKey::Escape));
        // Escape reaches the guest and then releases guest focus, so the user is
        // never trapped in the terminal by a line editor that ignores it.
        display_guest_focus = false;
        return true;
    case platform::key::Enter:
        display->send_key(static_cast<int>(TextKey::Enter));
        return true;
    case platform::key::Backspace:
        display->send_key(static_cast<int>(TextKey::Backspace));
        return true;
    case platform::key::Tab:
        display->send_key(static_cast<int>(TextKey::Tab));
        return true;
    case platform::key::Left:
        display->send_key(static_cast<int>(TextKey::Left));
        return true;
    case platform::key::Right:
        display->send_key(static_cast<int>(TextKey::Right));
        return true;
    default:
        break;
    }
    const int character = event_character(event);
    const bool paste = is_letter(character, 'V') && event.control;
    if (paste || character == 0x16) {
        const std::string text = host->clipboard_text();
        std::string normalized;
        normalized.reserve(text.size());
        for (std::size_t index = 0; index < text.size(); ++index) {
            const char ch = text[index];
            if (ch == '\r') {
                if (index + 1 < text.size() && text[index + 1] == '\n') {
                    continue;
                }
                normalized.push_back('\n');
            } else {
                normalized.push_back(ch);
            }
        }
        display->send_text(normalized);
        return true;
    }
    if (character != 0) {
        display->send_key(character);
        return true;
    }
    if (event.key >= 32 && event.key < 127) {
        display->send_key(event.key);
        return true;
    }
    // A key in the platform namespace with no character (navigation, modifiers)
    // is not guest input; consume it rather than turning it into a shortcut.
    return true;
}

void DebuggerSurface::Impl::forward_display_key(const platform::Event& event) {
    switch (event.key) {
    case platform::key::F5:
    case platform::key::F6:
    case platform::key::F9:
    case platform::key::F10:
    case platform::key::F11:
        key_down(event);
        return;
    default:
        break;
    }
    (void)handle_display_key(event);
}

DebuggerSurface::DebuggerSurface(DebugSession& session, IHostServices& host)
    : impl_(std::make_unique<Impl>(session, host)) {}

DebuggerSurface::~DebuggerSurface() = default;

void DebuggerSurface::resize(int width, int height) {
    impl_->width = std::max(kMinWidth, width);
    impl_->height = std::max(kMinHeight, height);
    impl_->recompute_layout();
}

int DebuggerSurface::width() const {
    return impl_->width;
}

int DebuggerSurface::height() const {
    return impl_->height;
}

const SurfaceLayout& DebuggerSurface::layout() const {
    return impl_->layout;
}

void DebuggerSurface::set_program_info(ProgramInfo program) {
    const bool changed = impl_->program.loaded != program.loaded;
    impl_->program = std::move(program);
    impl_->source_cache.clear();
    // A load is a new program even when the path and PC look the same: drop the
    // decoded-window cache so the first frame after it decodes afresh.
    impl_->disasm_cache.valid = false;
    if (impl_->program.loaded) {
        // A load ends any chooser/wizard state: the debugger now owns the screen.
        impl_->wizard = Impl::ProjectWizardState{};
        impl_->projects_dirty = true;
    } else {
        impl_->projects_dirty = true;
    }
    if (impl_->program.loaded && !impl_->program.path.empty() &&
        impl_->program.path.front() != '<') {
        // The host reports a successful load here; a synthetic program uses a
        // display path like "<catalog>" that is not worth offering back to the
        // picker.
        impl_->remember_recent(impl_->program.path);
    }
    if (impl_->program.loaded) {
        impl_->error_text.clear();
        impl_->memory_base = 0x2000;
        for (const MemoryRegion& region : impl_->session->layout().memory) {
            if (region.writable) {
                impl_->memory_base = region.base;
                break;
            }
        }
        impl_->disasm_base = impl_->program.entry;
        impl_->source_state.pinned = false;
        impl_->source_state.pinned_by_menu = false;
        impl_->source_state.index = 0;
        impl_->load_source(0);
    } else {
        impl_->memory_base = 0x2000;
        impl_->source_state.text = {"(no program loaded)"};
        impl_->source_state.loaded_id = 0xFFFFFFFFU;
    }
    if (changed) {
        for (Impl::ScrollState& state : impl_->scrolls) {
            state.offset = 0;
            state.autoscroll = true;
        }
        impl_->editing = false;
        impl_->edit_buffer.clear();
        impl_->menu_open = false;
        impl_->video_auto_opened = false;
        // A new target may or may not have a text terminal; re-evaluate the
        // device tabs and let DISPLAY become the default again.
        impl_->display_tab_chosen = false;
        impl_->display_guest_focus = false;
        impl_->display_snapshot_valid = false;
        impl_->recompute_layout();
    }
    impl_->clamp_scrolls();
}

const ProgramInfo& DebuggerSurface::program_info() const {
    return impl_->program;
}

bool DebuggerSurface::chooser_visible() const {
    return impl_->chooser_shown();
}

std::string DebuggerSurface::chooser_message() const {
    return impl_->chooser_message;
}

std::vector<std::string> DebuggerSurface::chooser_project_rows() const {
    return impl_->chooser_project_rows();
}

bool DebuggerSurface::project_wizard_visible() const {
    return impl_->wizard.open;
}

int DebuggerSurface::project_wizard_page() const {
    return impl_->wizard.page;
}

std::string DebuggerSurface::project_wizard_page_title() const {
    switch (impl_->wizard.page) {
    case 0: return "PROJECT";
    case 1: return "SOURCES";
    default: return "TARGETS";
    }
}

std::string DebuggerSurface::project_wizard_root() const {
    return impl_->wizard.root;
}

std::string DebuggerSurface::project_wizard_name() const {
    return impl_->wizard.name;
}

std::string DebuggerSurface::project_wizard_description() const {
    return impl_->wizard.description;
}

std::string DebuggerSurface::project_wizard_error() const {
    return impl_->wizard.error;
}

std::vector<std::string> DebuggerSurface::project_wizard_source_rows() const {
    return impl_->wizard_source_rows();
}

int DebuggerSurface::project_wizard_selected_sources() const {
    return impl_->wizard_selected_source_count();
}

std::vector<std::string> DebuggerSurface::project_wizard_target_rows() const {
    return impl_->wizard_target_rows();
}

bool DebuggerSurface::project_wizard_target_enabled(int index) const {
    if (index < 0 || index >= 3) {
        return false;
    }
    return impl_->wizard.targets[static_cast<std::size_t>(index)];
}

std::vector<std::string> DebuggerSurface::project_wizard_review() const {
    return impl_->wizard_review_lines();
}

bool DebuggerSurface::project_editor_visible() const {
    return impl_->editor.open;
}

int DebuggerSurface::project_editor_tab() const {
    return impl_->editor.tab;
}

std::string DebuggerSurface::project_editor_tab_title() const {
    switch (impl_->editor.tab) {
    case 0: return "GENERAL";
    case 1: return "SOURCES";
    case 2: return "TARGETS";
    case 3: return "LIBRARIES";
    default: return "BUILD";
    }
}

std::string DebuggerSurface::project_editor_root() const {
    return impl_->editor.location.root;
}

std::string DebuggerSurface::project_editor_name() const {
    return project::resolve_name(impl_->editor.draft,
                                 impl_->editor.location.root);
}

std::string DebuggerSurface::project_editor_error() const {
    return impl_->editor.error;
}

bool DebuggerSurface::project_editor_dirty() const {
    return impl_->project_editor_dirty();
}

bool DebuggerSurface::project_editor_confirm_visible() const {
    return impl_->editor.confirm;
}

std::vector<std::string> DebuggerSurface::project_editor_rows() const {
    return impl_->editor_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_source_rows() const {
    return impl_->editor_source_rows();
}

int DebuggerSurface::project_editor_source_count() const {
    return static_cast<int>(impl_->editor.draft.sources.size());
}

std::vector<std::string> DebuggerSurface::project_editor_target_rows() const {
    return impl_->editor_target_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_override_rows() const {
    return impl_->editor_override_rows();
}

std::vector<std::string>
DebuggerSurface::project_editor_target_source_rows() const {
    return impl_->editor_target_source_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_library_rows() const {
    return impl_->editor_library_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_build_rows() const {
    return impl_->editor_build_rows();
}

std::string DebuggerSurface::project_editor_build_status() const {
    return impl_->editor.build_status;
}

bool DebuggerSurface::project_editor_build_running() const {
    return impl_->editor.build_running;
}

void DebuggerSurface::set_repaint_callback(std::function<void()> callback) {
    impl_->repaint_callback = std::move(callback);
}

bool DebuggerSurface::project_editor_build_log_visible() const {
    return impl_->editor.build_log_open;
}

std::string DebuggerSurface::project_editor_build_log_text() const {
    return impl_->editor.build_log;
}

std::vector<std::string> DebuggerSurface::project_editor_external_command() const {
    return impl_->editor.external.argv;
}

std::string DebuggerSurface::project_editor_external_image() const {
    return impl_->editor.external.image;
}

bool DebuggerSurface::project_editor_external_trusted() const {
    return impl_->editor.external.confirmed;
}

bool DebuggerSurface::project_editor_external_confirm_visible() const {
    return impl_->editor.external_confirm;
}

bool DebuggerSurface::project_load_confirm_visible() const {
    return impl_->load_confirm.visible;
}

std::string DebuggerSurface::project_load_confirm_project() const {
    return impl_->load_confirm.request.name;
}

std::string DebuggerSurface::project_load_confirm_target() const {
    return impl_->load_confirm.request.target;
}

std::vector<std::string> DebuggerSurface::project_load_confirm_command() const {
    return impl_->load_confirm.request.command.argv;
}

std::string DebuggerSurface::project_load_confirm_image() const {
    return impl_->load_confirm.request.command.image;
}

bool DebuggerSurface::build_error_visible() const {
    return impl_->build_error_open;
}

std::string DebuggerSurface::build_error_text() const {
    return impl_->build_error_text;
}

std::string DebuggerSurface::build_error_heading() const {
    return impl_->build_error_heading;
}

std::string DebuggerSurface::build_error_notice() const {
    return impl_->build_error_notice;
}

int DebuggerSurface::build_error_scroll() const {
    return impl_->build_error_scroll;
}

std::string DebuggerSurface::status_text() const {
    return impl_->status_line();
}

std::string DebuggerSurface::memory_summary_text() const {
    std::string text = "MEMORY";
    if (!impl_->program.loaded) {
        return text + "\n(no target)";
    }
    for (const std::string& line : impl_->memory_usage_lines()) {
        text += "\n";
        text += line;
    }
    return text;
}

bool DebuggerSurface::memory_map_visible() const {
    return impl_->memory_map_view;
}

std::string DebuggerSurface::memory_map_text() const {
    std::string text;
    for (const std::string& line : impl_->memory_map_lines()) {
        if (!text.empty()) {
            text += "\n";
        }
        text += line;
    }
    return text;
}

void DebuggerSurface::set_error(std::string message) {
    impl_->error_text = std::move(message);
}

void DebuggerSurface::render(Canvas& canvas) {
    impl_->render(canvas);
}

void DebuggerSurface::tick() {
    // The windowed host calls this once per frame; a headless render does not.
    // That is the documented split the startup chooser uses to tell the
    // interactive application from a golden capture.
    impl_->interactive = true;
    if (impl_->editor.open) {
        return;
    }
    if (impl_->wizard.open) {
        return;
    }
    if (impl_->chooser_shown()) {
        // Describing a recent root parses its project document, so the chooser
        // refreshes the PROJECTS rows when an action changed the history, not
        // every frame.
        if (impl_->projects_dirty) {
            impl_->refresh_chooser_projects();
        }
        return;
    }
    if (impl_->video_tab && impl_->session->video() != nullptr &&
        !impl_->video_auto_opened) {
        FramebufferView frame;
        if (impl_->session->video()->frame(frame)) {
            if (!impl_->video_window) {
                impl_->video_window = platform::create_video_window();
            }
            if (impl_->video_window &&
                impl_->video_window->create("krdbg video",
                                            impl_->video_popout_width,
                                            impl_->video_popout_height)) {
                impl_->video_popped = true;
            }
            impl_->video_auto_opened = true;
        }
    }
    if (impl_->video_window && impl_->video_window->valid()) {
        platform::Event event;
        while (impl_->video_window->poll(event)) {
            if (event.kind == platform::Event::Kind::Quit) {
                impl_->video_window->destroy();
                impl_->video_popped = false;
            } else if (event.kind == platform::Event::Kind::KeyDown) {
                impl_->forward_video_key(event);
            }
        }
    }
    if (impl_->display_window && impl_->display_window->valid()) {
        platform::Event event;
        while (impl_->display_window->poll(event)) {
            if (event.kind == platform::Event::Kind::Quit) {
                impl_->display_window->destroy();
                impl_->display_popped = false;
            } else if (event.kind == platform::Event::Kind::KeyDown) {
                impl_->forward_display_key(event);
            } else if (event.kind == platform::Event::Kind::Resize) {
                // A user drag of the DISPLAY pop-out is a host-side grid
                // request: publish the new whole-cell grid so a guest polling
                // display_get_grid() sees the window size.
                if (event.width > 0 && event.height > 0) {
                    ITextDisplay* display = impl_->session->text_display();
                    if (display != nullptr) {
                        if (display->grid_locked()) {
                            // The guest owns this geometry; snap any attempted
                            // drag back to the fixed natural grid.
                            const Point natural = impl_->display_popout_size();
                            impl_->display_window->resize_client(natural.x,
                                                                 natural.y);
                        } else {
                            const int cell_width = display_cell_width();
                            const int cell_height = display_cell_height();
                            const int cols = std::max(
                                1, (event.width + cell_width / 2) / cell_width);
                            const int rows = std::max(
                                1, (event.height + cell_height / 2) / cell_height);
                            (void)display->resize_grid(rows, cols);
                        }
                    }
                }
            }
        }
    }
    if (!impl_->running || !impl_->program.loaded) {
        return;
    }
    // The screen updates once per frame, so this is how many instructions run
    // between updates. Ten thousand was hard-coded and made a long-running program
    // look stuck; the slice is a setting now, beside the instruction limit. The
    // id is qualified like every other aggregated setting (`vm.time_slice`).
    std::int64_t slice = 100000;
    const SettingsSnapshot live = impl_->host->settings_values();
    const auto found = live.values.find("vm.time_slice");
    if (found != live.values.end()) {
        if (const auto* value = std::get_if<std::int64_t>(&found->second)) {
            if (*value > 0) {
                slice = *value;
            }
        }
    }
    if (impl_->run_limit_active) {
        slice = std::min(slice, impl_->run_limit_remaining);
    }
    const StopResult result = impl_->session->run(static_cast<std::uint64_t>(slice));
    if (impl_->run_limit_active) {
        impl_->run_limit_remaining -= slice;
    }
    if (result.kind != StopKind::Budget) {
        impl_->running = false;
        impl_->note_stop(result);
    } else if (impl_->run_limit_active && impl_->run_limit_remaining <= 0) {
        impl_->running = false;
        impl_->note_stop(StopResult{StopKind::Budget, "instruction limit"});
    }
}

bool DebuggerSurface::handle_event(const platform::Event& event) {
    switch (event.kind) {
    case platform::Event::Kind::None:
        return true;
    case platform::Event::Kind::Quit:
        // The window close is one more editor exit path: an unsaved draft asks
        // SAVE / DISCARD / CANCEL first (docs/projects.md). A clean editor closes
        // and lets the window go.
        if (impl_->editor.open) {
            return impl_->project_editor_request_quit();
        }
        return false;
    case platform::Event::Kind::Resize:
        resize(event.width, event.height);
        return true;
    case platform::Event::Kind::KeyUp:
    case platform::Event::Kind::MouseUp:
        impl_->mouse_up();
        return true;
    case platform::Event::Kind::KeyDown: {
        const bool handled = impl_->key_down(event);
        return handled && !impl_->quit_requested;
    }
    case platform::Event::Kind::MouseDown:
        impl_->mouse_down(event);
        return !impl_->quit_requested;
    case platform::Event::Kind::MouseMove:
        impl_->mouse_move(event);
        return true;
    case platform::Event::Kind::Wheel:
        impl_->wheel(event);
        return true;
    }
    return true;
}

SurfacePanel DebuggerSurface::focused_panel() const {
    return impl_->focus;
}

bool DebuggerSurface::running() const {
    return impl_->running;
}

bool DebuggerSurface::popup_open() const {
    return impl_->popup || impl_->menu_open || impl_->source_state.menu ||
           impl_->settings_open;
}

Rect DebuggerSurface::context_menu_rect() const {
    return impl_->menu_open ? impl_->menu_rect : Rect{};
}

bool DebuggerSurface::editing() const {
    return impl_->editing;
}

bool DebuggerSurface::inspector_open() const {
    return impl_->inspector_open;
}

bool DebuggerSurface::tooltip_visible() const {
    return impl_->tooltip_visible;
}

bool DebuggerSurface::settings_open() const {
    return impl_->settings_open;
}

bool DebuggerSurface::video_popped() const {
    return impl_->video_popped;
}

bool DebuggerSurface::display_tab_active() const {
    return impl_->display_tab && impl_->display_available();
}

bool DebuggerSurface::display_guest_focus() const {
    return impl_->display_guest_focus;
}

bool DebuggerSurface::display_popped() const {
    return impl_->display_popped;
}

Point DebuggerSurface::display_cell_size() const {
    return impl_->display_cell_size();
}

Point DebuggerSurface::display_popout_size() const {
    return impl_->display_popout_size();
}

std::uint64_t DebuggerSurface::memory_base() const {
    return impl_->memory_base;
}

int DebuggerSurface::selected_frame() const {
    return impl_->selected_frame;
}

std::string DebuggerSurface::com_text() const {
    std::string text;
    for (const std::string& line : impl_->com_lines) {
        text += line;
        text += '\n';
    }
    text += impl_->com_current;
    return text;
}

int DebuggerSurface::com_queued() const {
    return static_cast<int>(impl_->com_input.size());
}

bool DebuggerSurface::com_overrun() const {
    IComPort* port = impl_->session->com_port();
    return impl_->com_queue_overrun ||
           (port != nullptr && port->status().overrun);
}

int DebuggerSurface::scroll_offset(SurfacePanel panel) const {
    if (panel == SurfacePanel::None) {
        return 0;
    }
    impl_->update_scroll(panel);
    return impl_->scroll_state(panel).offset;
}

} // namespace krdbg
