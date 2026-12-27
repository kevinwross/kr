#include "krdbg/surface.h"

#include "krdbg/disassembly.h"
#include "krdbg/image_map.h"
#include "krdbg/instruction_help.h"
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
#include <iterator>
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

// The register formats whose displayed value can seed the Memory pane's hex
// address on a left click: plain integer spellings. Floats, char and bool are
// values, not addresses, so clicking them never jumps the memory window.
bool state_integer_format(ValueFormat format) {
    return format == ValueFormat::Hex || format == ValueFormat::Unsigned ||
           format == ValueFormat::Signed;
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

// Startup chooser hit results. The actions are low single digits; each row group
// has its own base so a hit is both a class and an index.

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

// The on-disk identity of a source file for the debugger's source pane. A
// rebuild or an external editor save changes the timestamp (and often the
// size); comparing this before syncing keeps the shown text current without
// re-reading every source file on every frame.
std::string source_revision(std::string_view path) {
    std::error_code code;
    const std::string native = host_path(path);
    const auto modified = std::filesystem::last_write_time(native, code);
    if (code) {
        return "missing";
    }
    const auto size = std::filesystem::file_size(native, code);
    if (code) {
        return "missing";
    }
    return std::to_string(modified.time_since_epoch().count()) + ":" +
           std::to_string(size);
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

// Uppercase spelling for badges/headings ("KR232", "RUNTIME - CHOOSE ONE").
std::string upper_text(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(
            std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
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

// The project editor's ADD FOLDER scan: every regular file under `root` with a
// source extension, as a portable root-relative path. Hidden entries are
// skipped, so the editor never adds `.krdbg/build` objects, `.git` contents or
// dotfiles. An unreadable subdirectory is skipped rather than failing the whole
// scan; the editor validates whatever the user selects. (The New Project wizard
// never scans: its Sources list starts empty and only ADD FILES adds files.)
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

// The editor's field diagnostics are the shared model's, plus the one rule the
// model deliberately leaves to the naming side: `name` is not a stored path, but
// it names the default artifact (`<build_root>/<target>/debug/<name>.<target>`),
// so a separator would turn one image name into a directory tree. With a
// catalog the catalog-dependent rules (optimization, selections, listings)
// are validated too; without one the structural rules run and the missing
// catalog is reported on the field by the caller.
project::Diagnostics validate_editor_draft(const project::Project& model,
                                           std::string_view root,
                                           const TargetCatalog* catalog) {
    project::Diagnostics diagnostics =
        catalog != nullptr ? project::validate_project(model, *catalog, root)
                           : project::validate_project(model, root);
    if (model.name.find('/') != std::string::npos ||
        model.name.find('\\') != std::string::npos) {
        diagnostics.add_error(
            project::DiagnosticCode::InvalidValue, "name",
            "the project name must not contain a path separator");
    }
    return diagnostics;
}

// The absolute portable path of a build artifact the host reported: the editor
// stores `image` project-relative (the document's spelling) and the map/kernel
// fields absolute. Both spellings resolve here so one comparison and one
// filesystem read cover either shape.
std::string editor_artifact_path(std::string_view root, std::string_view path) {
    if (path.empty()) {
        return {};
    }
    if (project::is_absolute_path(path)) {
        return std::string(path);
    }
    return project::resolve_relative_path(root, path);
}

// The map sibling of an image: the builder writes `<image>.map` next to the
// image. Used only as a fallback when a host result does not name the map path.
std::string map_path_for_image(std::string_view image) {
    if (image.empty()) {
        return {};
    }
    return std::string(image) + ".map";
}

bool project_file_exists(std::string_view root, std::string_view relative) {
    if (relative.empty()) {
        return false;
    }
    const std::string absolute = editor_artifact_path(root, relative);
    if (absolute.empty()) {
        return false;
    }
    std::error_code code;
    const bool exists = std::filesystem::exists(host_path(absolute), code);
    return exists && !code;
}

// Compare a loaded program's path with a built artifact's path. ProgramInfo's
// path is the host's spelling (absolute in the windowed app, sometimes relative
// in tests); both sides are made absolute and compared case-insensitively on
// Windows, where a drive letter and directory spelling may differ in case.
bool same_program_image(std::string_view program_path, std::string_view image) {
    if (program_path.empty() || image.empty()) {
        return false;
    }
    const auto canonical = [](std::string_view path) {
        std::error_code code;
        std::filesystem::path absolute =
            std::filesystem::absolute(std::filesystem::path(host_path(path)),
                                      code);
        if (code) {
            absolute = std::filesystem::path(host_path(path));
        }
        std::string text = absolute.lexically_normal().generic_string();
#if defined(_WIN32)
        for (char& ch : text) {
            ch = static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        }
#endif
        return text;
    };
    const std::string left = canonical(program_path);
    const std::string right = canonical(image);
    return !left.empty() && left == right;
}

// One row of a catalog group as the editor renders it: Runtime & Libraries
// (`section == "libraries"`) and Boot (`section == "boot"`), in catalog order.
// A one-of group with `allow_none` gets a leading None row; that is the only
// row with an empty item_id. `selected` is what the draft's ProjectSelections
// currently says, with the catalog defaults applied when the group is absent.
struct CatalogItemRow {
    std::string group_id;
    std::string group_label;
    std::string item_id;
    std::string label;
    std::string description;
    bool one_of = false;
    bool is_none = false;
    bool selected = false;
    bool is_default = false;
    bool has_fallback = false;
    std::string fallback;
    bool far_calls = false;
};

std::vector<CatalogItemRow> catalog_section_rows(
    const TargetCatalog& catalog, std::string_view section,
    const project::ProjectSelections& selections) {
    std::vector<CatalogItemRow> rows;
    for (const TargetCatalogGroup& group : catalog.groups) {
        if (group.section != section) {
            continue;
        }
        const bool one_of = group.selection == TargetCatalogSelection::One;
        std::vector<std::string> chosen;
        if (selections.has_group(group.id)) {
            chosen = selections.for_group(group.id);
        } else if (one_of) {
            if (const TargetCatalogItem* item = group.default_item()) {
                chosen.push_back(item->id);
            }
        } else {
            for (const TargetCatalogItem* item : group.default_items()) {
                chosen.push_back(item->id);
            }
        }
        const auto is_chosen = [&chosen](std::string_view id) {
            return std::find(chosen.begin(), chosen.end(), id) != chosen.end();
        };
        if (one_of && group.allow_none) {
            CatalogItemRow row;
            row.group_id = group.id;
            row.group_label = group.label;
            row.is_none = true;
            row.one_of = true;
            row.label = "None";
            row.description =
                section == "boot"
                    ? "Build and load the program image alone."
                    : "No selection for this group.";
            row.selected = chosen.empty();
            rows.push_back(std::move(row));
        }
        for (const TargetCatalogItem& item : group.items) {
            CatalogItemRow row;
            row.group_id = group.id;
            row.group_label = group.label;
            row.item_id = item.id;
            row.label = item.label;
            row.description = item.description;
            row.one_of = one_of;
            row.selected = is_chosen(item.id);
            row.is_default = item.is_default;
            row.has_fallback = !item.fallback.empty();
            row.fallback = item.fallback;
            row.far_calls = item.far_calls;
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

// The portable root-relative spelling of `absolute`, including `../` segments
// when it leaves the root. Empty when `absolute` is not absolute, is empty, or
// has no lexical relationship to `root` (for example another Windows drive).
std::string relative_path_from_root(std::string_view root,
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
    return project::normalize_relative_path(relative.generic_string());
}

bool relative_path_escapes_root(std::string_view relative) {
    return relative == ".." ||
           (relative.size() >= 3 && relative.substr(0, 3) == "../");
}

// The reason written for an external entry created automatically when the user
// selects an out-of-root source/include/custom object. It is editable later in
// the EXTERNAL SOURCES block, like any other entry.
constexpr std::string_view kAutoExternalReason =
    "Selected from outside the project folder";

// The portable path stored for a selected file: project-relative (including
// ../ when it leaves the root) where possible, otherwise the normalized
// absolute path for another Windows drive.
std::string portable_path_from_root(std::string_view root,
                                    std::string_view absolute) {
    if (!project::is_absolute_path(absolute)) {
        return project::normalize_relative_path(absolute);
    }
    const std::string relative = relative_path_from_root(root, absolute);
    if (!relative.empty()) {
        return relative;
    }
    return project::resolve_relative_path(root, absolute);
}

bool path_is_external_candidate(std::string_view path) {
    return project::is_absolute_path(path) || relative_path_escapes_root(path);
}

// The root-relative portable spelling of `absolute` when it stays under `root`;
// empty when the path is outside the project. The editor uses
// portable_path_from_root for external selections, which stores ../ where
// possible and an absolute path only when no relative spelling exists.
std::string relative_to_root(std::string_view root,
                             std::string_view absolute) {
    const std::string relative = relative_path_from_root(root, absolute);
    if (relative.empty() || relative_path_escapes_root(relative)) {
        return {};
    }
    return relative;
}

// True when an existing `external` entry already covers `relative` (the exact
// file or a parent directory). Relative entries are normalized; absolute entries
// are compared lexically against the root-resolved candidate.
bool external_entry_covers(const project::Project& project, std::string_view root,
                           std::string_view relative) {
    if (relative.empty()) {
        return false;
    }
    const bool path_absolute = project::is_absolute_path(relative);
    const bool compare_absolute = path_absolute || !root.empty();
    std::filesystem::path candidate;
    if (compare_absolute) {
        const std::string resolved =
            path_absolute ? std::string(relative)
                          : project::resolve_relative_path(root, relative);
        candidate = std::filesystem::path(host_path(resolved)).lexically_normal();
    }
    for (const project::ExternalEntry& entry : project.external) {
        if (entry.path.empty()) {
            continue;
        }
        const bool entry_absolute = project::is_absolute_path(entry.path);
        if (compare_absolute) {
            if (entry_absolute && root.empty() && !path_absolute) {
                continue;
            }
            std::filesystem::path base;
            if (entry_absolute) {
                base = std::filesystem::path(host_path(entry.path)).lexically_normal();
            } else {
                const std::string normalized =
                    project::normalize_relative_path(entry.path);
                if (normalized.empty()) {
                    continue;
                }
                if (root.empty()) {
                    continue;
                }
                base = std::filesystem::path(host_path(
                           project::resolve_relative_path(root, normalized)))
                           .lexically_normal();
            }
            const std::filesystem::path nested = candidate.lexically_relative(base);
            if (!nested.empty() && nested != "." &&
                *nested.begin() != "..") {
                return true;
            }
            if (nested == ".") {
                return true;
            }
            continue;
        }
        const std::string normalized =
            project::normalize_relative_path(entry.path);
        if (normalized.empty()) {
            continue;
        }
        if (relative == normalized ||
            (relative.size() > normalized.size() &&
             relative.compare(0, normalized.size(), normalized) == 0 &&
             relative[normalized.size()] == '/')) {
            return true;
        }
    }
    return false;
}

bool external_entry_matches_exact_path(const project::ExternalEntry& entry,
                                       std::string_view path) {
    if (entry.path.empty() || path.empty()) {
        return false;
    }
    const bool entry_absolute = project::is_absolute_path(entry.path);
    const bool path_absolute = project::is_absolute_path(path);
    if (entry_absolute || path_absolute) {
        if (!entry_absolute || !path_absolute) {
            return false;
        }
        return std::filesystem::path(host_path(entry.path)).lexically_normal() ==
               std::filesystem::path(host_path(path)).lexically_normal();
    }
    return project::normalize_relative_path(entry.path) ==
           project::normalize_relative_path(path);
}

// Adds the explicit external entry for user-selected outside paths unless an
// existing entry already covers the path. Hand-edited documents without an
// entry are not repaired here: this runs only on the add/edit actions.
void ensure_auto_external_entries(project::Project& draft, std::string_view root,
                                  const std::vector<std::string>& paths) {
    for (const std::string& path : paths) {
        if (path.empty() || !path_is_external_candidate(path) ||
            external_entry_covers(draft, root, path)) {
            continue;
        }
        draft.external.push_back(
            project::ExternalEntry{path, std::string(kAutoExternalReason)});
    }
}

std::string trim_text(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end &&
           (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
            text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin &&
           (text[end - 1] == ' ' || text[end - 1] == '\t' ||
            text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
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
        // Register/value rows keep their label and displayed value separately:
        // each has its own exact-character hit box and the value editor
        // replaces only the value.
        std::string label_text;
        std::string value_text;
        Rect label_rect;
        Rect value_rect;
        bool writable = true;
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
    [[nodiscard]] std::vector<MemberView> inspector_members() const;

    enum class ToolbarAction {
        None,
        Run,
        Reset,
        Load,
        Build,
        ShowError,
        Project,
        Kernel,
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
    // --- Recents-first Home (docs/project-workflow-implementation.md §3.1) ---
    void draw_home(Canvas& canvas);
    [[nodiscard]] bool chooser_shown() const;
    // A Home recents row: a host recent entry plus the display facts computed
    // from it (file present, compatible with the model context). Present rows
    // are drawn first in host order, then missing rows; `is_continue` marks the
    // newest compatible entry even when it is missing.
    struct HomeRowState {
        RecentEntry entry;
        bool available = false;
        bool compatible = true;
        bool is_continue = false;
    };
    std::vector<HomeRowState> home_rows_cache;
    std::vector<std::string> home_targets_cache;
    std::vector<TargetCatalogExample> home_examples_cache;
    std::string home_examples_target;
    std::string home_target;
    int home_selected = -1;
    int home_continue_index = -1;
    int home_missing_count = 0;
    bool home_examples_expanded = false;
    std::string home_message;
    bool home_message_error = false;
    bool home_dirty = true;
    int home_hover = -1;
    // Rebuilds rows/targets/examples from the host recents and catalogs. Keeps
    // the selected row by identity when it is still present.
    void refresh_home();
    [[nodiscard]] bool home_target_locked_value() const;
    [[nodiscard]] int home_row_at(int x, int y) const;
    [[nodiscard]] std::vector<std::string> home_row_text() const;
    void home_activate(int index);
    void home_continue_recent(int index);
    // One-shot startup helper: Continue the newest compatible recent only when
    // called on the first interactive tick with Home up and the setting on.
    void maybe_auto_continue_home();
    void home_edit_project(int index);
    void home_locate(int index);
    void home_remove(int index);
    void home_open_file();
    void home_open_path(const std::string& path);
    void home_open_project();
    void home_new_project();
    void home_select_target(int index);
    void home_open_example(int index);
    void home_mouse(const platform::Event& event);
    bool home_key(const platform::Event& event);

    struct ProjectWizardState {
        bool open = false;
        // Two pages: 0 = PROJECT (folder/name/description + compact target
        // selector), 1 = SOURCES + REVIEW (CREATE here).
        int page = 0;
        std::string root;
        std::string name;
        std::string description;
        struct SourceRow {
            std::string path;
            bool selected = true;
        };
        std::vector<SourceRow> sources;
        // The targets with a usable installed catalog, in canonical order. The
        // PROJECT page carries them as a compact single-select chip row; a
        // target-locked host has the one fixed, read-only chip.
        std::vector<std::string> targets;
        int target_cursor = 0;
        // Set by layout_project_wizard: the compact chip text (without the
        // model display name) when the long labels would wrap past the value
        // column, e.g. at 120% font scale in the minimum window.
        bool target_chip_compact = false;
        // Page 0 keyboard focus: 0 = name, 1 = description, 2 = target selector.
        // Page 1 keeps a keyboard cursor over the source rows.
        int field = 0;
        // The name starts as the folder's leaf name. The first typed character
        // replaces it (rather than appending to a name the user did not choose),
        // and an explicit edit stops treating it as a default.
        bool name_pristine = true;
        int source_cursor = 0;
        // First source row visible in the fixed row window; a project can have
        // more source files than the wizard can draw at once.
        int source_scroll = 0;
        std::string error;
    };
    // One drawn wizard text row: absolute position, string, colour and font.
    struct WizardLine {
        int x = 0;
        int y = 0;
        std::string text;
        Color color;
        FontRole role = FontRole::MonoSmall;
        int scale = 1;
    };
    // The wizard's metric-driven frame, recomputed in layout_project_wizard().
    // Every y is absolute; the draw path and the observable text rows both read
    // this so tests exercise the geometry that is actually painted.
    struct WizardFrame {
        int card_x = 0;
        int card_y = 0;
        int card_w = 0;
        int card_h = 0;
        int left = 0;
        int inner = 0;
        int header_rule_y = 0;
        int footer_y = 0;
        int source_y0 = 0;
        int source_pitch = 0;
        int source_h = 0;
        int source_visible = 0;
        int review_top = 0;
        std::vector<WizardLine> lines;
    };
    WizardFrame wizard_frame;
    [[nodiscard]] bool wizard_visible() const { return wizard.open; }
    void start_project_wizard(std::string root);
    // Computes the wizard card size, every control rectangle and every wrapped
    // text row from the Canvas scaled text metrics. Called by recompute_layout.
    void layout_project_wizard();
    // Drops the source list (cursor/scroll too): called when the project folder
    // changes, since relative source paths belong to the old root.
    void wizard_clear_sources();
    void wizard_next();
    void wizard_back();
    void wizard_cancel();
    void wizard_choose_folder();
    void wizard_create_project();
    void wizard_toggle_source(int index);
    void wizard_select_target(int index);
    void wizard_add_sources();
    [[nodiscard]] std::vector<std::string> wizard_source_rows() const;
    [[nodiscard]] std::vector<std::string> wizard_target_rows() const;
    // One compact selector chip's text: the long form names the model, the
    // compact fallback drops the display name when the row would not fit.
    [[nodiscard]] std::string wizard_target_row_text(int index,
                                                     bool compact) const;
    [[nodiscard]] std::vector<std::string> wizard_review_lines() const;
    // The PROJECT page's "<folder>/<name>.krNproj" preview with placeholders
    // for a still-empty folder or name.
    [[nodiscard]] std::string wizard_project_file_preview() const;
    [[nodiscard]] project::Project wizard_project_model() const;
    [[nodiscard]] int wizard_selected_source_count() const;
    [[nodiscard]] std::string wizard_selected_target() const;
    void draw_project_wizard(Canvas& canvas);
    bool wizard_key(const platform::Event& event);
    void wizard_click(const platform::Event& event);
    [[nodiscard]] const char* wizard_primary_label() const;

    // --- Project workflow editor (docs/project-workflow-implementation.md §7) --
    //
    // The editor edits a copy of the open project: `saved` is the committed
    // document, `draft` the user's working copy, and the dirty state is the
    // model inequality. The document is re-parsed only by the host's load; this
    // layer reuses the model's validator and the host's writer, never a parser.
    // The Project card's editable text fields (the advanced target fields live
    // on the Build card's advanced row; both use this one edit buffer).
    enum class EditorField {
        Name = 0,
        Description,
        BuildRoot,
        Output,
        Entry,
        Base,
        Includes,
        Defines,
    };
    // One merged target catalog, probed lazily through host->target_catalog().
    // The cache is dropped whenever host->catalog_generation() changes (a
    // project/settings/toolchain change or an overlay/base catalog edit the
    // host detected), so overlay edits reach the editor and Home. A failed
    // probe keeps the error so the editor can say why the target is unavailable
    // instead of silently drawing no controls.
    struct CatalogEntry {
        bool probed = false;
        bool ok = false;
        TargetCatalog catalog;
        std::string error;
    };
    mutable std::map<std::string, CatalogEntry> catalogs;
    mutable std::uint64_t catalogs_generation = 0;
    [[nodiscard]] const CatalogEntry& catalog_entry(const std::string& target) const;
    [[nodiscard]] std::vector<std::string> available_targets() const;
    // SAVE AS... modal: target radio list over available_targets().
    struct SaveAsState {
        bool open = false;
        std::vector<std::string> targets;
        int cursor = 0;
    };
    // The Build card's MEMORY MAP state. It is based on the last successful
    // build: a later failed/clean build keeps the map but marks it stale. The
    // generation counters are how live spans stay truthful: only a Build & Debug
    // that loaded THIS build sets loaded_generation == generation, and only
    // those spans are drawn.
    struct EditorMapState {
        bool has_build = false;
        bool stale = false;
        int generation = 0;
        int loaded_generation = -1;
        int tab = 0;  // 0 = Program, 1 = Kernel
        bool program_ok = false;
        ImageMap program;
        std::string program_error;
        std::string program_map_path;
        std::string image;  // absolute built user image
        bool kernel_present = false;
        bool kernel_ok = false;
        ImageMap kernel;
        std::string kernel_error;
        std::string kernel_map_path;
        std::string kernel_image;  // absolute built kernel image
        bool full_open = false;
        int full_scroll = 0;
        std::string notice;  // COPY MAP / diagnostics notice
        // Inline SECTIONS rows the last layout fitted into the editor viewport
        // (at most 14); the full-map modal always has every row.
        int section_rows = 0;
    };
    // A staged ADD FILES / ADD FOLDER result. In-root files are applied
    // immediately; out-of-root files get an explicit external entry with the
    // generated reason automatically.
    struct PendingSourceAdd {
        std::vector<std::string> sources;
        std::vector<std::string> external_paths;
        int unsupported = 0;
        int duplicate = 0;
        int unrepresentable = 0;
        bool from_folder = false;
    };
    // The prompt for editing an existing `external` entry's path/reason.
    // AddReason is retained as an unused UI state while external entries are
    // now created automatically. `entry` is the draft.external index for edits.
    struct ExternalPromptState {
        enum class Kind { AddReason, EditPath, EditReason };
        bool open = false;
        Kind kind = Kind::AddReason;
        int entry = -1;
        std::string buffer;
        std::string error;
        PendingSourceAdd pending;
    };
    struct ProjectEditorState {
        bool open = false;
        project::Project draft;
        project::Project saved;
        // Version-3 multi-target session: the whole document draft and its
        // saved snapshot. `draft`/`saved` are the active profile's resolved
        // view; edits are synced into `multi_draft` before a profile switch,
        // save or dirty check. False/empty for a v2 document.
        bool multi = false;
        project::MultiTargetProject multi_draft;
        project::MultiTargetProject multi_saved;
        project::ProjectLocation location;
        project::Diagnostics diagnostics;
        // The last action failure or the first field diagnostic; empty while the
        // draft is clean and the last action succeeded.
        std::string error;
        TargetCatalog catalog;
        bool has_catalog = false;
        std::string catalog_error;
        // The one scrolling editor: `section` is the last anchor jumped to;
        // `scroll` is the pixel offset of the card content; `content_height` is
        // refreshed by layout().
        int section = 0;
        int scroll = 0;
        int content_height = 0;
        // Content-space top of the Memory Map panel from the last layout pass
        // (-1 when there is no map). Auto-scroll and the direct map jump use it.
        int map_offset = -1;
        // One text edit in progress. `edit_field` is an EditorField index;
        // `edit_buffer` is what the user is typing; Enter commits, Escape reverts.
        bool editing = false;
        int edit_field = -1;
        std::string edit_buffer;
        // SOURCES multi-select: indices into draft.sources, in row order. The
        // bulk REMOVE SELECTED / MOVE actions act on this set; a row click (or
        // its checkbox) toggles it.
        std::set<int> source_selected;
        int source_cursor = -1;
        // EXTERNAL SOURCES block in the SOURCES card: one selected entry row
        // for the edit/remove actions, and the shared prompt overlay.
        int external_cursor = -1;
        ExternalPromptState external_prompt;
        // Custom objects: one selected row index for remove / reorder.
        int object_cursor = -1;
        // SAVE AS... target selector.
        SaveAsState save_as;
        // Dirty-close confirmation (SAVE / DISCARD / CANCEL).
        bool confirm = false;
        int confirm_focus = 0;
        // Build card state. `last_good_images` records the last image a target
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
        enum class BuildAction { None, Build, BuildDebug, Clean, External };
        BuildAction build_action = BuildAction::None;
        bool build_running = false;
        // The external command: what the host resolved without running
        // it, its resolution failure, and the confirmation card. `confirmed` in
        // the struct mirrors the host's session trust; the surface never runs the
        // command without it.
        ProjectExternalBuild external;
        std::string external_error;
        bool external_confirm = false;
        int external_focus = 0;  // 0 = TRUST & RUN, 1 = CANCEL
        // Whether the pending external-build confirmation was raised by
        // BUILD & DEBUG (it loads after the command succeeds) or plain BUILD.
        bool external_debug = false;
        EditorMapState map;
    };
    ProjectEditorState editor;
    // Drag state of the editor's visible scrollbar (the track/thumb are hit
    // tested in project_editor_click and moved in mouse_move()).
    bool editor_scrollbar_dragging = false;
    int editor_scrollbar_drag_y = 0;
    int editor_scrollbar_drag_scroll = 0;
    // Content-space Y of each section anchor, filled by layout_project_editor_cards.
    std::array<int, 5> editor_anchor_offsets{};
    // The scrolling-card layout pass. `scroll` is the content offset; with
    // `assign` false it only measures (returns the total content height and
    // refreshes editor_anchor_offsets), so recompute_layout can clamp the scroll
    // before writing the visible rectangles.
    int layout_project_editor_cards(int scroll, bool assign);
    [[nodiscard]] int editor_map_panel_height();
    // Installed by the windowed host around a build so command progress can
    // redraw immediately instead of waiting for the build to return.
    std::function<void()> repaint_callback;
    // The parts of a closed editor session that outlive it for the same project:
    // the last build's results, complete log and memory map, and the build/load
    // generation counters that decide whether live spans are current. Reopening
    // the editor restores them, so a failed build stays inspectable after
    // returning to the debugger and the map panel survives unchanged.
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
        EditorMapState map;
    };
    ProjectEditorRetained retained_editor;
    // The PROJECT toolbar picker shown over the debugger when no project is
    // open (Open Project / New Project / CANCEL).
    bool project_picker_open = false;
    int project_picker_focus = 0;
    std::string project_picker_error;
    // The legacy v1 migration prompt: target radio list + convert + Save As.
    struct LegacyPromptState {
        bool open = false;
        std::string file;
        std::vector<std::string> targets;
        int cursor = 0;
        std::string error;
    };
    LegacyPromptState legacy_prompt;
    [[nodiscard]] bool project_editor_available() const;
    [[nodiscard]] bool project_editor_visible() const { return editor.open; }
    [[nodiscard]] bool project_editor_dirty() const;
    [[nodiscard]] project::MultiTargetProject project_editor_multi_current() const;
    void project_editor_sync_multi();
    void project_editor_select_profile(const std::string& target);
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
    // --- Editor open/close and section anchors --------------------------------
    void open_project_editor(int section);
    void close_project_editor();
    void retain_project_editor_state();
    void restore_project_editor_state();
    void project_editor_request_close();
    // Window-close entry: a dirty draft raises the same SAVE / DISCARD / CANCEL
    // card the editor's own exit paths use. Returns true when the card is now up
    // (the window stays open); false when the editor closed and the window may
    // quit. A later DISCARD/SAVE sets `quit_requested`, so the event's return
    // value closes the window without a second confirmation.
    bool project_editor_request_quit();
    // Jump the one scrolling editor to a section anchor (0..4).
    void project_editor_jump_to(int section);
    // Successful BUILD / BUILD & DEBUG: scroll to the Build card's Memory Map
    // heading (clamped to the end when the panel is taller than the viewport).
    void project_editor_scroll_to_map();
    // Failed build: stay at the Build card's status/error/log area, never on a
    // stale map below it.
    void project_editor_focus_build();
    // The Project card / Build card text fields share one edit buffer.
    [[nodiscard]] std::string editor_field_value(int field) const;
    void editor_set_field(int field, const std::string& value);
    void project_editor_begin_edit(int field);
    void project_editor_commit_edit();
    void project_editor_cancel_edit();
    [[nodiscard]] bool project_editor_validate();
    // Sources card actions (multi-select add/remove, reorder).
    void project_editor_add_sources();
    void project_editor_add_folder();
    // Stage a picker result: in-root files go straight into `plan.sources`;
    // escaping files also need an explicit `external` entry and reason. When
    // any external path is pending, open the reason prompt instead of applying.
    void project_editor_stage_sources(PendingSourceAdd plan, bool from_folder);
    void project_editor_apply_pending_sources(const PendingSourceAdd& plan,
                                              const std::string& reason);
    [[nodiscard]] PendingSourceAdd project_editor_plan_files(
        const std::vector<std::string>& files) const;
    // External Sources block + prompt overlay.
    void project_editor_select_external(int index);
    void project_editor_begin_external_prompt(ExternalPromptState::Kind kind,
                                              int entry);
    void project_editor_confirm_external_prompt();
    void project_editor_cancel_external_prompt();
    void project_editor_remove_external();
    void project_editor_toggle_source(int index);
    void project_editor_remove_selected_sources();
    void project_editor_move_source(int delta);
    // Runtime & Libraries / Boot catalog groups.
    void project_editor_toggle_group_item(const std::string& group_id,
                                          const std::string& item_id);
    void project_editor_select_none(const std::string& group_id);
    // Custom objects (add/remove/reorder).
    void project_editor_add_object();
    void project_editor_remove_object();
    void project_editor_move_object(int delta);
    // Save / Save As target switch / build actions.
    bool project_editor_save();
    bool project_editor_save_as();
    void project_editor_open_save_as();
    void project_editor_confirm_save_as();
    // v2 -> v3 Save As: one profile per installed target, written as `.krproj`.
    void project_editor_confirm_save_as_multi();
    void project_editor_run_build(bool clean, bool debug);
    // BUILD ALL (v3 only): builds every profiled target in canonical order,
    // active target first; Build only (no load).
    void project_editor_run_build_all();
    void project_editor_complete_build(
        const std::vector<ProjectBuildStatus>& results,
        const std::string& error, bool clean, bool debug, bool host_ok,
        bool external);
    void project_editor_refresh_external();
    void project_editor_request_external_build();
    void project_editor_run_external_build();
    // Memory map panel state.
    void project_editor_apply_build_map(
        const std::vector<ProjectBuildStatus>& results, bool clean);
    void project_editor_choose_map_tab(int tab);
    void project_editor_open_full_map();
    void project_editor_close_full_map();
    void project_editor_copy_map(bool full);
    [[nodiscard]] bool editor_map_live() const;
    [[nodiscard]] std::vector<std::string> editor_map_lines() const;
    [[nodiscard]] std::vector<std::string> editor_source_rows() const;
    [[nodiscard]] std::vector<std::string> editor_external_source_rows() const;
    [[nodiscard]] std::vector<std::string> editor_library_rows() const;
    [[nodiscard]] std::vector<std::string> editor_boot_rows() const;
    [[nodiscard]] std::vector<std::string> editor_custom_object_rows() const;
    [[nodiscard]] std::vector<std::string> editor_build_rows() const;
    [[nodiscard]] std::string editor_return_label() const;
    [[nodiscard]] std::vector<std::string> editor_save_as_target_rows() const;
    // PROJECT picker (no open project) and legacy v1 migration prompt.
    void open_project_picker();
    void close_project_picker();
    void draw_project_picker(Canvas& canvas);
    void project_picker_click(const platform::Event& event);
    bool project_picker_key(const platform::Event& event);
    [[nodiscard]] bool begin_legacy_prompt();
    void legacy_prompt_select(int index);
    void legacy_prompt_cancel();
    void legacy_prompt_confirm();
    void draw_legacy_prompt(Canvas& canvas);
    void legacy_prompt_click(const platform::Event& event);
    bool legacy_prompt_key(const platform::Event& event);
    void draw_project_editor(Canvas& canvas);
    void draw_project_editor_map(Canvas& canvas);
    void draw_project_editor_full_map(Canvas& canvas);
    void draw_project_editor_save_as(Canvas& canvas);
    void draw_project_editor_confirm(Canvas& canvas);
    void draw_project_editor_log(Canvas& canvas);
    void draw_project_editor_external(Canvas& canvas);
    void draw_project_editor_external_prompt(Canvas& canvas);
    bool project_editor_key(const platform::Event& event);
    void project_editor_click(const platform::Event& event);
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
    // change - "(read-only)" for a fixed target capability, or the build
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
        std::string loaded_revision;
    };

    void load_source(int index);
    void sync_source();
    [[nodiscard]] const SourceFile* current_source() const;
    [[nodiscard]] std::string register_text(const RegisterDef& def,
                                            const ScalarValue& value) const;
    // --- Register value editing (exact-character State hit boxes) -----------
    // Right-clicking a writable register's value characters starts an inline
    // edit prefilled with the displayed value and the caret at its end;
    // typing/arrows/Home/End/Backspace/Delete and a click inside the value all
    // move the caret. Enter or a click outside commits and ends the edit;
    // Escape cancels it without writing. `state_edit` never stays active for a
    // read-only register: only `begin_state_edit` opens it and the click path
    // checks `RegisterDef.writable` first.
    [[nodiscard]] bool state_edit_matches(const StateRow& row) const;
    [[nodiscard]] bool state_edit_row_rects(Rect& band, Rect& value,
                                            Rect& cell) const;
    void begin_state_edit(const StateRow& row);
    void commit_state_edit();
    void cancel_state_edit();
    [[nodiscard]] int state_edit_caret_for_x(int x, int value_x) const;
    // --- Tooltips ------------------------------------------------------------
    // Places a (possibly multi-line) tooltip near the pointer, wrapping each
    // logical line to the window and keeping the box fully on screen. A
    // single-line tooltip keeps the historical 20px box; a multi-line one is
    // auto-sized to the wrapped rows.
    void set_tooltip(std::string text, int anchor_x, int anchor_y);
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
    // `ui.auto_continue` (default on): the first interactive tick may Continue
    // once; the latch is consumed even when disabled, not on Home, or no
    // compatible recent exists, so returning Home can never retrigger it.
    bool auto_continue = true;
    bool auto_continue_attempted = false;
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
    struct DisasmColumns {
        int mnemonic_x = 0;
        int comment_x = 0;
    };
    [[nodiscard]] DisasmColumns disasm_columns(const Rect& rect) const;
    int selected_frame = 0;
    struct StateEdit {
        bool active = false;
        std::string group;
        int index = 0;
        unsigned bits = 32;
        ValueFormat format = ValueFormat::Hex;
        // The full value text being edited (prefilled with the displayed
        // value) and the caret index in it (0..buffer.size(), at end at start).
        std::string buffer;
        int cursor = 0;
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
    // The wrapped rows the tooltip draws (one entry for a single-line tooltip,
    // possibly several for an instruction tooltip).
    std::vector<std::string> tooltip_lines;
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
    ProjectWizardState wizard;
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
    // PROJECT is permanent and immediately after BUILD (docs/project-workflow-
    // implementation.md §3.2): with an open project it opens the editor; with
    // none it shows the Open Project / New Project picker.
    place(layout.toolbar_project, "PROJECT");
    // ERROR appears only while a failed build's text is retained, so a healthy
    // session's toolbar keeps the committed layout.
    if (!build_error_text.empty()) {
        place(layout.toolbar_error, "ERROR");
    } else {
        layout.toolbar_error = Rect{};
    }
    layout.kernel_visible = host->supports_kernel_load();
    if (layout.kernel_visible) {
        place(layout.toolbar_kernel, "KERNEL");
    } else {
        layout.toolbar_kernel = Rect{};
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

    // Recents-first Home (docs/project-workflow-implementation.md §3.1): a
    // full-screen surface with a recents column on the left and start actions,
    // examples and model context on the right. The row arrays are filled only
    // for rows that fit; the draw path and the hit tests read the same rects.
    layout.home_panel = Rect{0, 0, w, h};
    const int home_left = 64;
    const int home_right_w = std::min(360, std::max(280, w * 25 / 100));
    const int home_right_x = w - 64 - home_right_w;
    const int home_left_w = std::max(320, home_right_x - 28 - home_left);
    const int home_top = 48;
    layout.home_row_count = 0;
    layout.home_example_count = 0;
    layout.home_target_count = 0;
    for (Rect& rect : layout.home_rows) rect = Rect{};
    for (Rect& rect : layout.home_row_primary) rect = Rect{};
    for (Rect& rect : layout.home_row_secondary) rect = Rect{};
    for (Rect& rect : layout.home_row_remove) rect = Rect{};
    for (Rect& rect : layout.home_examples) rect = Rect{};
    for (Rect& rect : layout.home_target_choices) rect = Rect{};
    layout.home_examples_all = Rect{};

    // Target selector chips in the right header (krdbg_demo only).
    if (!home_target_locked_value()) {
        const int count = std::min<int>(
            static_cast<int>(home_targets_cache.size()), 3);
        int chip_x = home_right_x + home_right_w;
        for (int index = count - 1; index >= 0; --index) {
            const std::string& id =
                home_targets_cache[static_cast<std::size_t>(index)];
            const int chip_w =
                std::max(52, Canvas::text_width(id, FontRole::MonoSmall) + 18);
            chip_x -= chip_w;
            layout.home_target_choices[static_cast<std::size_t>(index)] =
                Rect{chip_x, home_top + 34, chip_w, 22};
            chip_x -= 6;
        }
        layout.home_target_count = count;
    }

    // START SOMETHING card: unified Open File, Open Project, New Project.
    const int start_y = home_top + 66;
    const int start_h = 172;
    layout.home_open_file =
        Rect{home_right_x + 10, start_y + 10, home_right_w - 20, 36};
    layout.home_open_project =
        Rect{home_right_x + 10, start_y + 54, home_right_w - 20, 30};
    layout.home_new_project =
        Rect{home_right_x + 10, start_y + 92, home_right_w - 20, 30};
    layout.home_quit = Rect{w - 64 - 72, h - 34, 72, 22};

    // EXAMPLES card: three rows, or every catalog example when expanded.
    const int examples_y = start_y + start_h + 14;
    const int examples_h = 186;
    layout.home_examples_all = Rect{home_right_x + 10, examples_y + examples_h - 30,
                                    home_right_w - 20, 22};
    const int shown_examples = std::min(
        {static_cast<int>(home_examples_cache.size()),
         home_examples_expanded ? 8 : 3, 8});
    for (int index = 0; index < shown_examples; ++index) {
        layout.home_examples[static_cast<std::size_t>(index)] =
            Rect{home_right_x + 10, examples_y + 42 + index * 24,
                 home_right_w - 20, 22};
    }
    layout.home_example_count = shown_examples;

    // Left column: present recents first, then the MISSING group, each row a
    // fixed height that fits the window; rows that would cross the footer are
    // dropped from both draw and hit-testing.
    int row_y = home_top + 106;
    bool in_missing = false;
    for (int index = 0;
         index < static_cast<int>(home_rows_cache.size()) && index < 10;
         ++index) {
        const HomeRowState& row = home_rows_cache[static_cast<std::size_t>(index)];
        const bool missing = !row.available;
        if (missing && !in_missing) {
            in_missing = true;
            if (index > 0) {
                row_y += 26;  // MISSING heading
            }
        }
        const int row_h = missing ? 44 : 56;
        if (row_y + row_h > h - 68) {
            break;
        }
        const Rect rect{home_left, row_y, home_left_w, row_h};
        layout.home_rows[static_cast<std::size_t>(index)] = rect;
        if (missing) {
            // LOCATE... / REMOVE are available even for another model's entry:
            // history cleanup is not a cross-model open.
            layout.home_row_primary[static_cast<std::size_t>(index)] =
                Rect{rect.x + rect.width - 190, row_y + 8, 84, 26};
            layout.home_row_remove[static_cast<std::size_t>(index)] =
                Rect{rect.x + rect.width - 94, row_y + 8, 80, 26};
        } else if (row.compatible) {
            if (row.entry.kind == RecentEntryKind::Project) {
                layout.home_row_primary[static_cast<std::size_t>(index)] =
                    Rect{rect.x + rect.width - 252, row_y + 14, 138, 28};
                layout.home_row_secondary[static_cast<std::size_t>(index)] =
                    Rect{rect.x + rect.width - 102, row_y + 16, 92, 24};
            } else {
                layout.home_row_primary[static_cast<std::size_t>(index)] =
                    Rect{rect.x + rect.width - 96, row_y + 14, 80, 28};
            }
        }
        layout.home_row_count = index + 1;
        row_y += row_h + 8;
    }

    // The New Project wizard is a modal card centred like the chooser. Its size,
    // controls, row pitches and wrapped text all come from the Canvas text
    // metrics at the current font scale (100% or 120%) and reflow to the window.
    layout_project_wizard();

    // The project workflow editor: ONE scrolling modal of cards. The header,
    // section anchors (jump links, not tabs), pinned return control, footer and
    // the overlays are fixed; the card rectangles are written by
    // layout_project_editor_cards() from the same scroll offset the draw path
    // reads, so a clipped/offscreen control has an empty rectangle.
    const int editor_width = std::min(1312, w - 40);
    const int editor_height = std::min(840, h - 24);
    layout.project_editor_panel =
        Rect{(w - editor_width) / 2, (h - editor_height) / 2, editor_width,
             editor_height};
    const int editor_left = layout.project_editor_panel.x + 28;
    const int editor_inner = editor_width - 56;
    const auto editor_boot_entries = [&]() {
        if (!editor.open || !editor.has_catalog) {
            return std::vector<CatalogItemRow>{};
        }
        return catalog_section_rows(editor.catalog, "boot",
                                    editor.draft.selections);
    };
    const bool boot_present = !editor_boot_entries().empty();
    const std::array<std::string_view, 5> editor_anchor_labels{
        "01 PROJECT", "02 SOURCES", "03 RUNTIME & LIBRARIES", "04 BOOT",
        "05 BUILD"};
    int editor_anchor_x = editor_left;
    for (std::size_t index = 0; index < editor_anchor_labels.size(); ++index) {
        if (index == 3 && !boot_present) {
            layout.project_editor_anchors[index] = Rect{};
            continue;
        }
        const int anchor_width =
            Canvas::text_width(editor_anchor_labels[index], FontRole::MonoSmall) +
            22;
        layout.project_editor_anchors[index] =
            Rect{editor_anchor_x, layout.project_editor_panel.y + 86,
                 anchor_width, 26};
        editor_anchor_x += anchor_width + 6;
    }
    layout.project_editor_content =
        Rect{editor_left, layout.project_editor_panel.y + 120, editor_inner,
             editor_height - 120 - 56};
    const std::string return_label = editor_return_label();
    const int return_width =
        std::max(150, Canvas::text_width(return_label, FontRole::MonoSmall) + 30);
    layout.project_editor_return =
        Rect{layout.project_editor_panel.x + editor_width - 28 - return_width,
             layout.project_editor_panel.y + 18, return_width, 30};
    if (editor.open) {
        const int old_scroll = editor.scroll;
        const int editor_content_height =
            layout_project_editor_cards(old_scroll, false);
        editor.content_height = editor_content_height;
        const int max_scroll =
            std::max(0, editor_content_height - layout.project_editor_content.height);
        editor.scroll = std::clamp(old_scroll, 0, max_scroll);
        layout_project_editor_cards(editor.scroll, true);
        layout.project_editor_scroll = editor.scroll;
        layout.project_editor_content_height = editor_content_height;
    } else {
        layout.project_editor_scroll = 0;
        layout.project_editor_content_height = 0;
    }
    // Visible editor scrollbar (right margin of the scrolling content) and the
    // direct Memory Map jump chip in the anchor row. Both are empty when they
    // have nothing to offer (content fits / no map yet).
    layout.project_editor_scrollbar = Rect{};
    layout.project_editor_scrollbar_thumb = Rect{};
    layout.project_editor_map_anchor = Rect{};
    layout.project_editor_map_anchor_label.clear();
    if (editor.open) {
        const Rect& content = layout.project_editor_content;
        const int max_scroll =
            std::max(0, editor.content_height - content.height);
        if (max_scroll > 0) {
            layout.project_editor_scrollbar =
                Rect{content.x + content.width + 8, content.y, 8,
                     content.height};
            const int track_h = layout.project_editor_scrollbar.height;
            const int thumb_h = std::clamp(
                track_h * content.height /
                    std::max(1, editor.content_height),
                24, track_h);
            const int thumb_y =
                layout.project_editor_scrollbar.y +
                (track_h - thumb_h) * editor.scroll / max_scroll;
            layout.project_editor_scrollbar_thumb =
                Rect{layout.project_editor_scrollbar.x, thumb_y,
                     layout.project_editor_scrollbar.width, thumb_h};
        }
        if (editor.map.has_build) {
            int anchor_x = editor_left;
            for (const Rect& anchor : layout.project_editor_anchors) {
                if (!anchor.empty()) {
                    anchor_x = std::max(anchor_x, anchor.x + anchor.width + 6);
                }
            }
            const std::array<std::string_view, 2> labels{"MEMORY MAP", "MAP"};
            for (std::string_view label : labels) {
                const int anchor_w =
                    Canvas::text_width(label, FontRole::MonoSmall) + 22;
                if (anchor_x + anchor_w <= editor_left + editor_inner) {
                    layout.project_editor_map_anchor_label =
                        std::string(label);
                    layout.project_editor_map_anchor =
                        Rect{anchor_x, layout.project_editor_panel.y + 86,
                             anchor_w, 26};
                    break;
                }
            }
        }
    }
    const int editor_footer_y =
        layout.project_editor_panel.y + editor_height - 42;
    int editor_right = layout.project_editor_panel.x + editor_width - 28;
    const auto editor_footer_button = [&](Rect& rect, std::string_view label) {
        const int width =
            std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
        editor_right -= width;
        rect = Rect{editor_right, editor_footer_y, width, 28};
        editor_right -= 10;
    };
    editor_footer_button(layout.project_editor_cancel, "CANCEL");
    editor_footer_button(layout.project_editor_save_as, "SAVE AS...");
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

    // SAVE AS... target selector: a compact card with one radio row per installed
    // catalog target, then CHOOSE FOLDER & SAVE / CANCEL.
    {
        const int save_width = std::min(540, editor_width - 80);
        const int save_height = 300;
        layout.project_editor_save_as_panel =
            Rect{(w - save_width) / 2, (h - save_height) / 2, save_width,
                 save_height};
        for (int index = 0;
             index < static_cast<int>(layout.project_editor_save_as_targets.size());
             ++index) {
            layout.project_editor_save_as_targets[static_cast<std::size_t>(index)] =
                Rect{layout.project_editor_save_as_panel.x + 24,
                     layout.project_editor_save_as_panel.y + 100 + index * 34,
                     save_width - 48, 30};
        }
        int save_right =
            layout.project_editor_save_as_panel.x + save_width - 24;
        const int save_y =
            layout.project_editor_save_as_panel.y + save_height - 48;
        const auto save_button = [&](Rect& rect, std::string_view label) {
            const int width =
                std::max(96, Canvas::text_width(label, FontRole::MonoSmall) + 22);
            save_right -= width;
            rect = Rect{save_right, save_y, width, 28};
            save_right -= 10;
        };
        save_button(layout.project_editor_save_as_cancel, "CANCEL");
        save_button(layout.project_editor_save_as_confirm, "CHOOSE FOLDER & SAVE");
        layout.project_editor_save_as_multi =
            editor.multi
                ? Rect{}
                : Rect{layout.project_editor_save_as_panel.x + 24,
                       layout.project_editor_save_as_panel.y + save_height - 48,
                       250, 28};
    }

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

    // External-source reason/edit prompt: one text line, a validation error
    // line and APPLY/ADD + CANCEL.
    {
        const int prompt_width = std::min(640, editor_width - 80);
        const int prompt_height = 224;
        layout.project_editor_external_prompt_panel =
            Rect{(w - prompt_width) / 2, (h - prompt_height) / 2, prompt_width,
                 prompt_height};
        layout.project_editor_external_prompt_field =
            Rect{layout.project_editor_external_prompt_panel.x + 24,
                 layout.project_editor_external_prompt_panel.y + 92,
                 prompt_width - 48, 30};
        int prompt_right =
            layout.project_editor_external_prompt_panel.x + prompt_width - 24;
        const int prompt_y =
            layout.project_editor_external_prompt_panel.y + prompt_height - 48;
        const auto prompt_button = [&](Rect& rect, std::string_view label) {
            const int width =
                std::max(96, Canvas::text_width(label, FontRole::MonoSmall) + 24);
            prompt_right -= width;
            rect = Rect{prompt_right, prompt_y, width, 28};
            prompt_right -= 10;
        };
        prompt_button(layout.project_editor_external_prompt_cancel, "CANCEL");
        prompt_button(layout.project_editor_external_prompt_confirm, "APPLY");
    }

    // Read-only build-log overlay (the log viewer pattern the full-map modal
    // reuses): panel, scrolled content, COPY and CLOSE.
    const auto read_only_panel = [&](bool open, Rect& panel, Rect& content,
                                     Rect& copy, Rect& close) {
        if (!open) {
            panel = Rect{};
            content = Rect{};
            copy = Rect{};
            close = Rect{};
            return;
        }
        const int panel_width = std::min(1000, w - 40);
        const int panel_height = std::min(680, h - 40);
        panel = Rect{(w - panel_width) / 2, (h - panel_height) / 2, panel_width,
                     panel_height};
        content = Rect{panel.x + 18, panel.y + 42, panel_width - 36,
                       panel_height - 100};
        const int footer = panel.y + panel_height - 38;
        const auto button = [](Rect& rect, int x, int y, std::string_view label) {
            const int width =
                std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
            rect = Rect{x, y, width, 24};
            return width;
        };
        const int close_width = button(close, 0, footer, "CLOSE");
        button(close, panel.x + panel_width - 18 - close_width, footer, "CLOSE");
        const int copy_width = button(copy, 0, footer, "COPY");
        button(copy, close.x - 8 - copy_width, footer, "COPY");
    };
    read_only_panel(editor.open && editor.build_log_open,
                    layout.project_editor_log_panel,
                    layout.project_editor_log_content,
                    layout.project_editor_log_copy,
                    layout.project_editor_log_close);

    // OPEN FULL MAP modal: the same read-only viewer over the raw map text.
    {
        if (editor.open && editor.map.full_open) {
            const int map_width = std::min(1060, w - 40);
            const int map_height = std::min(700, h - 40);
            layout.project_editor_full_map_panel =
                Rect{(w - map_width) / 2, (h - map_height) / 2, map_width,
                     map_height};
            layout.project_editor_full_map_content =
                Rect{layout.project_editor_full_map_panel.x + 18,
                     layout.project_editor_full_map_panel.y + 46,
                     map_width - 36, map_height - 104};
            const int footer =
                layout.project_editor_full_map_panel.y + map_height - 38;
            const auto map_button = [](Rect& rect, int x, int y,
                                       std::string_view label) {
                const int width = std::max(
                    84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
                rect = Rect{x, y, width, 24};
                return width;
            };
            const int close_width = map_button(layout.project_editor_full_map_close,
                                               0, footer, "CLOSE");
            map_button(layout.project_editor_full_map_close,
                       layout.project_editor_full_map_panel.x + map_width - 18 -
                           close_width,
                       footer, "CLOSE");
            const int copy_width = map_button(layout.project_editor_full_map_copy,
                                              0, footer, "COPY MAP");
            map_button(layout.project_editor_full_map_copy,
                       layout.project_editor_full_map_close.x - 8 - copy_width,
                       footer, "COPY MAP");
        } else {
            layout.project_editor_full_map_panel = Rect{};
            layout.project_editor_full_map_content = Rect{};
            layout.project_editor_full_map_copy = Rect{};
            layout.project_editor_full_map_close = Rect{};
        }
    }

    // The PROJECT toolbar picker: Open Project / New Project / CANCEL.
    {
        const int picker_width = std::min(460, w - 80);
        const int picker_height = 224;
        layout.project_picker_panel =
            Rect{(w - picker_width) / 2, (h - picker_height) / 2, picker_width,
                 picker_height};
        const int row_x = layout.project_picker_panel.x + 24;
        const int row_w = picker_width - 48;
        layout.project_picker_open =
            Rect{row_x, layout.project_picker_panel.y + 84, row_w, 30};
        layout.project_picker_new =
            Rect{row_x, layout.project_picker_panel.y + 122, row_w, 30};
        layout.project_picker_cancel =
            Rect{row_x, layout.project_picker_panel.y + 176, row_w, 28};
    }

    // Legacy v1 migration prompt: choose one target, convert, Save As.
    {
        const int prompt_width = std::min(540, w - 80);
        const int prompt_height = 304;
        layout.legacy_prompt_panel =
            Rect{(w - prompt_width) / 2, (h - prompt_height) / 2, prompt_width,
                 prompt_height};
        for (int index = 0;
             index < static_cast<int>(layout.legacy_prompt_targets.size());
             ++index) {
            layout.legacy_prompt_targets[static_cast<std::size_t>(index)] =
                Rect{layout.legacy_prompt_panel.x + 24,
                     layout.legacy_prompt_panel.y + 112 + index * 34,
                     prompt_width - 48, 30};
        }
        const int prompt_footer =
            layout.legacy_prompt_panel.y + prompt_height - 48;
        int prompt_right = layout.legacy_prompt_panel.x + prompt_width - 24;
        const auto prompt_button = [&](Rect& rect, std::string_view label) {
            const int width =
                std::max(96, Canvas::text_width(label, FontRole::MonoSmall) + 22);
            prompt_right -= width;
            rect = Rect{prompt_right, prompt_footer, width, 28};
            prompt_right -= 10;
        };
        prompt_button(layout.legacy_prompt_cancel, "CANCEL");
        prompt_button(layout.legacy_prompt_confirm, "CONVERT & SAVE");
    }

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
        const auto popup_button = [](Rect& rect, int x, int y,
                                     std::string_view label) {
            const int width =
                std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
            rect = Rect{x, y, width, 24};
            return width;
        };
        const int close_width = popup_button(layout.build_error_close, 0,
                                             error_footer, "CLOSE");
        popup_button(layout.build_error_close,
                     layout.build_error_panel.x + error_width - 18 - close_width,
                     error_footer, "CLOSE");
        const int copy_width = popup_button(layout.build_error_copy, 0,
                                            error_footer, "COPY");
        popup_button(layout.build_error_copy,
                     layout.build_error_close.x - 8 - copy_width, error_footer,
                     "COPY");
    } else {
        layout.build_error_panel = Rect{};
        layout.build_error_content = Rect{};
        layout.build_error_copy = Rect{};
        layout.build_error_close = Rect{};
    }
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

DebuggerSurface::Impl::DisasmColumns
DebuggerSurface::Impl::disasm_columns(const Rect& rect) const {
    int max_bytes = 4;
    for (const DisasmEntry& entry : disasm_entries) {
        if (entry.valid) {
            max_bytes = std::max(
                max_bytes,
                std::min(8, static_cast<int>(entry.instruction.length)));
        }
    }
    const bool grouped = max_bytes > 4;
    const std::string byte_field =
        grouped ? "00000000 00000000" : "00 00 00 00 ";
    const int byte_x = rect.x + 104;
    const int mnemonic_x =
        byte_x + Canvas::text_width(byte_field, FontRole::MonoSmall) + 8;
    int max_instruction_width = 0;
    for (const DisasmEntry& entry : disasm_entries) {
        if (entry.valid) {
            max_instruction_width = std::max(
                max_instruction_width,
                Canvas::text_width(entry.instruction.mnemonic + " " +
                                       entry.instruction.operands,
                                   FontRole::MonoSmall));
        }
    }
    constexpr int comment_space = 96;
    const int comment_x =
        mnemonic_x +
        std::max(40, std::min(max_instruction_width + 12,
                              std::max(40, rect.x + rect.width - mnemonic_x -
                                               comment_space - 8)));
    return DisasmColumns{mnemonic_x, comment_x};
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
    source_state.loaded_revision.clear();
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
    source_state.loaded_revision = source_revision(source.path);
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
}

void DebuggerSurface::Impl::sync_source() {
    if (!program.loaded) {
        return;
    }
    // A rebuild or an editor save outside krdbg can change any source file.
    // Detect a changed file here even when it is the pinned/currently shown
    // one, then re-read it before drawing the pane.
    if (const SourceFile* shown = current_source(); shown != nullptr) {
        if (source_revision(shown->path) != source_state.loaded_revision) {
            load_source(source_state.index);
        }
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

bool DebuggerSurface::Impl::state_edit_matches(const StateRow& row) const {
    return state_edit.active && row.kind == StateRow::Kind::Register &&
           row.group == state_edit.group && row.index == state_edit.index;
}

bool DebuggerSurface::Impl::state_edit_row_rects(Rect& band, Rect& value,
                                                 Rect& cell) const {
    if (!state_edit.active) {
        return false;
    }
    const int offset = scroll_state(SurfacePanel::State).offset;
    for (const StateRow& row : state_rows()) {
        if (!state_edit_matches(row)) {
            continue;
        }
        band = row.rect;
        band.y -= offset * row_height();
        cell = band;
        value = row.value_rect;
        value.y -= offset * row_height();
        return true;
    }
    return false;
}

void DebuggerSurface::Impl::begin_state_edit(const StateRow& row) {
    // The caller checks RegisterDef.writable; this guard keeps the invariant
    // even if another path grows an entry point.
    if (!row.writable) {
        return;
    }
    state_edit = StateEdit{};
    state_edit.active = true;
    state_edit.group = row.group;
    state_edit.index = row.index;
    state_edit.bits = row.bits;
    state_edit.format = row.format;
    // Prefill with the current displayed value and put the caret at its end.
    // A failed read shows "?", which is not a value to edit.
    state_edit.buffer = row.value_text == "?" ? std::string() : row.value_text;
    state_edit.cursor = static_cast<int>(state_edit.buffer.size());
    editing = false;
    edit_buffer.clear();
}

void DebuggerSurface::Impl::cancel_state_edit() {
    state_edit.active = false;
    state_edit.buffer.clear();
    state_edit.cursor = 0;
}

void DebuggerSurface::Impl::commit_state_edit() {
    if (!state_edit.active) {
        return;
    }
    const std::string buffer = state_edit.buffer;
    std::uint64_t bits = 0;
    bool valid = !buffer.empty();
    char* end = nullptr;
    if (valid) {
        switch (state_edit.format) {
        case ValueFormat::Hex:
            bits = std::strtoull(buffer.c_str(), &end, 16);
            break;
        case ValueFormat::Unsigned:
            bits = std::strtoull(buffer.c_str(), &end, 10);
            break;
        case ValueFormat::Signed:
            bits = static_cast<std::uint64_t>(
                std::strtoll(buffer.c_str(), &end, 10));
            break;
        case ValueFormat::Float32: {
            const float value = std::strtof(buffer.c_str(), &end);
            bits = std::bit_cast<std::uint32_t>(value);
            break;
        }
        case ValueFormat::Float64: {
            const double value = std::strtod(buffer.c_str(), &end);
            bits = std::bit_cast<std::uint64_t>(value);
            break;
        }
        case ValueFormat::Char: {
            // The displayed form is 'c'; a bare character is accepted too. An
            // edit that kept the quotes commits that quoted character.
            std::size_t at = 0;
            if (buffer.size() >= 3 && buffer.front() == '\'' &&
                buffer.back() == '\'') {
                at = 1;
            }
            bits = static_cast<unsigned char>(buffer[at]);
            end = const_cast<char*>(buffer.c_str()) + buffer.size();
            break;
        }
        case ValueFormat::Bool: {
            std::string lower = buffer;
            for (char& ch : lower) {
                ch = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(ch)));
            }
            if (lower == "1" || lower == "true") {
                bits = 1;
            } else if (lower == "0" || lower == "false") {
                bits = 0;
            } else {
                valid = false;
                break;
            }
            end = const_cast<char*>(buffer.c_str()) + buffer.size();
            break;
        }
        }
        valid = valid && end != nullptr && *end == '\0';
    }
    if (valid) {
        session->write_value(state_edit.group, state_edit.index,
                             ScalarValue{bits, state_edit.bits});
    }
    cancel_state_edit();
}

int DebuggerSurface::Impl::state_edit_caret_for_x(int x, int value_x) const {
    const std::string& buffer = state_edit.buffer;
    const int count = static_cast<int>(buffer.size());
    if (x <= value_x) {
        return 0;
    }
    int previous = 0;
    for (int index = 1; index <= count; ++index) {
        const int prefix_width = Canvas::text_width(
            std::string_view(buffer).substr(0, static_cast<std::size_t>(index)),
            FontRole::MonoSmall);
        if (x < value_x + prefix_width) {
            return x < value_x + (previous + prefix_width) / 2 ? index - 1
                                                               : index;
        }
        previous = prefix_width;
    }
    return count;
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
    // Every VM shows 16 bytes per line; 16 scrollable rows cover 256 bytes.
    for (int row = 0; row < 16; ++row) {
        const std::uint64_t address =
            base + static_cast<std::uint64_t>(row) * 16U;
        std::array<std::uint8_t, 16> bytes{};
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
    std::function<void(const MemberView&, int, bool, const std::string&)>
        append_member;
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
        const bool expandable = value.expandable;
        const bool is_expanded = value.expanded;
        add(std::move(value));
        if (!expandable || !is_expanded) {
            return;
        }
        for (const MemberView& member : session->members(variable)) {
            append_member(member, depth + 1, global, key);
        }
    };
    append_member = [&](const MemberView& member, int depth, bool global,
                        const std::string& parent_key) {
        if (depth > 10) {
            return;
        }
        const std::string key = parent_key + "." + member.name;
        VarRow child;
        child.depth = depth;
        child.key = key;
        child.text = member.name + " = " + member.value;
        child.value = member.value;
        child.expandable = member.has_children;
        child.expanded = expanded.count(key) != 0;
        child.member = member;
        child.has_member = true;
        child.global = global;
        const bool expandable = child.expandable;
        const bool is_expanded = child.expanded;
        add(std::move(child));
        if (!expandable || !is_expanded) {
            return;
        }
        for (const MemberView& nested : session->members(member)) {
            append_member(nested, depth + 1, global, key);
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
                const std::string label = def.label;
                const std::string value_text =
                    ok ? register_text(def, value) : "?";
                std::string text = label + "  " + value_text;
                const int column =
                    static_cast<int>(index) % std::max(1, columns);
                const int row_x = layout.state.x + 8 + column * cell;
                push(StateRow::Kind::Register, std::move(text),
                     Rect{row_x, y, cell, row_height()},
                     def.role == RegisterRole::Pc && def.writable);
                StateRow& added = rows.back();
                added.group = group.id;
                added.index = static_cast<int>(index);
                added.bits = def.bits;
                added.format = def.format;
                added.writable = def.writable;
                added.label_text = label;
                added.value_text = value_text;
                // Exact-character hit boxes: only the glyphs of the label and
                // of the displayed value, not the empty rest of the cell.
                added.label_rect = Rect{
                    row_x, y, Canvas::text_width(label, FontRole::MonoSmall),
                    row_height()};
                added.value_rect = Rect{
                    row_x +
                        Canvas::text_width(label + "  ", FontRole::MonoSmall),
                    y, Canvas::text_width(value_text, FontRole::MonoSmall),
                    row_height()};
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
                     Rect{cell_x, y, cell_width, row_height()},
                     set && flag.writable);
                StateRow& added = rows.back();
                added.group = group.id;
                added.index = static_cast<int>(index);
                added.writable = flag.writable;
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
    if (!layout.toolbar_project.empty()) {
        draw_button(canvas, layout.toolbar_project, "PROJECT", ui::theme::kText,
                    ui::theme::kBorder);
    }
    if (!layout.toolbar_error.empty()) {
        // A retained build failure is still reachable after CLOSE.
        draw_button(canvas, layout.toolbar_error, "ERROR", ui::theme::kBad,
                    ui::theme::kBad);
    }
    if (layout.kernel_visible) {
        draw_button(canvas, layout.toolbar_kernel, "KERNEL", ui::theme::kText,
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
            case StopKind::Unresolved:
                left = "not resolved";
                if (!last_stop_message.empty()) {
                    left += ": " + last_stop_message;
                }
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
           !editor.open && !legacy_prompt.open && !project_picker_open;
}

bool DebuggerSurface::Impl::home_target_locked_value() const {
    return host->target_locked();
}

namespace {

std::string home_entry_name(const RecentEntry& entry) {
    if (entry.path.empty()) {
        return "(unnamed)";
    }
    const std::filesystem::path path(host_path(entry.path));
    const std::string stem = path.stem().generic_string();
    return stem.empty() ? path.filename().generic_string() : stem;
}

std::string home_kind_badge(RecentEntryKind kind) {
    switch (kind) {
    case RecentEntryKind::Project: return "PROJECT";
    case RecentEntryKind::Source: return "SOURCE";
    case RecentEntryKind::Image: return "IMAGE";
    }
    return "FILE";
}

} // namespace

std::vector<std::string> DebuggerSurface::Impl::home_row_text() const {
    std::vector<std::string> rows;
    for (const HomeRowState& row : home_rows_cache) {
        std::string line;
        if (!row.available) {
            line = "MISSING  ";
        }
        line += home_kind_badge(row.entry.kind) + "  " +
                home_entry_name(row.entry) + "  " +
                (row.entry.target.empty() ? std::string("?") : row.entry.target) +
                "  " + row.entry.path;
        if (row.is_continue) {
            line += "  [continue]";
        }
        if (!row.compatible) {
            line += "  disabled";
        }
        rows.push_back(std::move(line));
    }
    return rows;
}

void DebuggerSurface::Impl::refresh_home() {
    std::string selected_path;
    std::string selected_target;
    if (home_selected >= 0 &&
        home_selected < static_cast<int>(home_rows_cache.size())) {
        const HomeRowState& selected =
            home_rows_cache[static_cast<std::size_t>(home_selected)];
        selected_path = selected.entry.path;
        selected_target = selected.entry.target;
    }

    std::vector<HomeRowState> present;
    std::vector<HomeRowState> missing;
    std::string continue_path;
    std::string continue_target;
    const bool locked = host->target_locked();
    const std::string active = host->active_target();
    const std::string compatible_target =
        locked && !active.empty() ? active : std::string();
    const std::vector<RecentEntry>& entries = host->recent_entries();
    for (std::size_t index = 0;
         index < entries.size() && index < kMaxRecentEntries; ++index) {
        HomeRowState row;
        row.entry = entries[index];
        // A model-specific VM host shows only recents for its locked target:
        // other models' entries and unresolved/empty-target entries are hidden
        // (the stored history is untouched; krdbg_demo still shows them all).
        if (locked) {
            const bool for_locked_target =
                !active.empty() && !row.entry.target.empty() &&
                row.entry.target == active;
            if (!for_locked_target) {
                continue;
            }
        }
        std::error_code code;
        row.available =
            !row.entry.path.empty() &&
            std::filesystem::exists(host_path(row.entry.path), code) && !code;
        row.compatible = recent_entry_compatible(row.entry, compatible_target);
        if (row.compatible && continue_path.empty()) {
            continue_path = row.entry.path;
            continue_target = row.entry.target;
        }
        (row.available ? present : missing).push_back(std::move(row));
    }
    home_rows_cache.clear();
    home_rows_cache.insert(home_rows_cache.end(), present.begin(), present.end());
    home_rows_cache.insert(home_rows_cache.end(), missing.begin(), missing.end());
    home_continue_index = -1;
    home_missing_count = static_cast<int>(missing.size());
    for (std::size_t index = 0; index < home_rows_cache.size(); ++index) {
        HomeRowState& row = home_rows_cache[index];
        row.is_continue = !continue_path.empty() &&
                          same_recent_identity(row.entry.path, row.entry.target,
                                               continue_path, continue_target);
        if (row.is_continue) {
            home_continue_index = static_cast<int>(index);
        }
    }

    // Targets with a usable catalog; a locked host offers only its own model.
    // The host's active target is the last-used model (or the loaded image /
    // project's target), so the selector follows it; with no active target the
    // demo starts on kr232 when its catalog loads.
    home_targets_cache = available_targets();
    const std::string active_target = host->active_target();
    if (!active_target.empty() &&
        std::find(home_targets_cache.begin(), home_targets_cache.end(),
                  active_target) != home_targets_cache.end()) {
        home_target = active_target;
    }
    if (!home_target.empty() &&
        std::find(home_targets_cache.begin(), home_targets_cache.end(),
                  home_target) == home_targets_cache.end()) {
        home_target.clear();
    }
    if (home_target.empty()) {
        if (std::find(home_targets_cache.begin(), home_targets_cache.end(),
                      "kr232") != home_targets_cache.end()) {
            home_target = "kr232";
        } else if (!home_targets_cache.empty()) {
            home_target = home_targets_cache.front();
        }
    }
    home_examples_cache.clear();
    home_examples_target.clear();
    if (!home_target.empty()) {
        const CatalogEntry& entry = catalog_entry(home_target);
        if (entry.ok) {
            home_examples_target = home_target;
            home_examples_cache = entry.catalog.examples;
        }
    }

    int selected = -1;
    if (!selected_path.empty()) {
        for (std::size_t index = 0; index < home_rows_cache.size(); ++index) {
            const HomeRowState& row = home_rows_cache[index];
            if (same_recent_identity(row.entry.path, row.entry.target,
                                     selected_path, selected_target)) {
                selected = static_cast<int>(index);
                break;
            }
        }
    }
    if (selected < 0) {
        selected = home_continue_index >= 0
                       ? home_continue_index
                       : (home_rows_cache.empty() ? -1 : 0);
    }
    home_selected = selected;
    home_dirty = false;
    recompute_layout();
}

int DebuggerSurface::Impl::home_row_at(int x, int y) const {
    for (int index = 0; index < layout.home_row_count; ++index) {
        if (layout.home_rows[static_cast<std::size_t>(index)].contains(x, y)) {
            return index;
        }
    }
    return -1;
}

void DebuggerSurface::Impl::home_continue_recent(int index) {
    if (index < 0 || index >= static_cast<int>(home_rows_cache.size())) {
        return;
    }
    const HomeRowState row = home_rows_cache[static_cast<std::size_t>(index)];
    if (!row.compatible) {
        home_message =
            "this entry targets " +
            (row.entry.target.empty() ? std::string("an unknown model")
                                      : row.entry.target) +
            "; this debugger cannot open it";
        home_message_error = true;
        recompute_layout();
        return;
    }
    if (!row.available) {
        home_locate(index);
        return;
    }
    home_message.clear();
    home_message_error = false;
    error_text.clear();
    running = false;
    session->pause();
    const std::string before = host->active_target();
    std::string error;
    if (host->load_recent(row.entry, error)) {
        clear_build_error();
        note_load_result(before);
        home_dirty = true;
        home_selected = -1;
        recompute_layout();
        return;
    }
    if (begin_legacy_prompt()) {
        return;
    }
    if (project_load_confirm_begin()) {
        return;
    }
    if (!error.empty()) {
        home_message = error;
        home_message_error = true;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::maybe_auto_continue_home() {
    if (!auto_continue || home_continue_index < 0 || !chooser_shown()) {
        return;
    }
    // Use the same action as Enter/Continue: target compatibility, missing
    // newest via LOCATE (never an older fallback), load/trust/legacy prompts
    // and failure reporting all stay in home_continue_recent.
    home_continue_recent(home_continue_index);
}

void DebuggerSurface::Impl::home_edit_project(int index) {
    if (index < 0 || index >= static_cast<int>(home_rows_cache.size())) {
        return;
    }
    const HomeRowState row = home_rows_cache[static_cast<std::size_t>(index)];
    if (row.entry.kind != RecentEntryKind::Project) {
        return;
    }
    if (!row.compatible) {
        home_message = "this project targets " +
                       (row.entry.target.empty() ? std::string("an unknown model")
                                                 : row.entry.target) +
                       "; this debugger is locked to " + host->active_target();
        home_message_error = true;
        recompute_layout();
        return;
    }
    if (!row.available) {
        home_locate(index);
        return;
    }
    home_message.clear();
    home_message_error = false;
    std::string error;
    const bool opened =
        row.entry.target.empty()
            ? host->open_project(row.entry.path, error)
            : host->open_project(row.entry.path, row.entry.target, error);
    if (!opened) {
        if (begin_legacy_prompt()) {
            return;
        }
        if (!project_load_confirm_begin() && !error.empty()) {
            home_message = error;
            home_message_error = true;
        }
        recompute_layout();
        return;
    }
    if (project_editor_available()) {
        open_project_editor(0);
    } else {
        home_message = "the project could not be opened";
        home_message_error = true;
        recompute_layout();
    }
}

void DebuggerSurface::Impl::home_locate(int index) {
    if (index < 0 || index >= static_cast<int>(home_rows_cache.size())) {
        return;
    }
    const RecentEntry entry = home_rows_cache[static_cast<std::size_t>(index)].entry;
    std::string new_path;
    std::string error;
    if (!host->choose_recent_replacement(entry, new_path, error)) {
        if (!error.empty()) {
            home_message = error;
            home_message_error = true;
            recompute_layout();
        }
        return;
    }
    if (new_path.empty()) {
        return;
    }
    home_message.clear();
    home_message_error = false;
    if (!host->relocate_recent(entry.path, entry.target, new_path, error)) {
        home_message = error.empty() ? "the recent entry could not be relocated"
                                     : error;
        home_message_error = true;
        recompute_layout();
        return;
    }
    home_message = "located " + home_entry_name(entry);
    home_message_error = false;
    home_dirty = true;
    refresh_home();
}

void DebuggerSurface::Impl::home_remove(int index) {
    if (index < 0 || index >= static_cast<int>(home_rows_cache.size())) {
        return;
    }
    const RecentEntry entry = home_rows_cache[static_cast<std::size_t>(index)].entry;
    std::string error;
    if (!host->forget_recent(entry.path, entry.target, error)) {
        if (!error.empty()) {
            home_message = error;
            home_message_error = true;
            recompute_layout();
            return;
        }
    }
    home_message = "removed " + home_entry_name(entry);
    home_message_error = false;
    home_dirty = true;
    refresh_home();
}

void DebuggerSurface::Impl::home_open_file() {
    home_message.clear();
    home_message_error = false;
    std::string path;
    std::string error;
    if (!host->choose_open_file(path, error)) {
        if (!error.empty()) {
            home_message = error;
            home_message_error = true;
            recompute_layout();
        }
        return;
    }
    if (path.empty()) {
        return;
    }
    home_open_path(path);
}

void DebuggerSurface::Impl::home_open_path(const std::string& path) {
    home_message.clear();
    home_message_error = false;
    error_text.clear();
    const std::string filename =
        std::filesystem::path(host_path(path)).filename().generic_string();
    if (project::is_project_file_name(filename)) {
        std::string error;
        if (host->open_project(path, error)) {
            if (project_editor_available()) {
                open_project_editor(0);
            } else {
                home_message = "the project could not be opened";
                home_message_error = true;
                recompute_layout();
            }
            return;
        }
        if (begin_legacy_prompt()) {
            return;
        }
        if (!error.empty()) {
            home_message = error;
            home_message_error = true;
        }
        recompute_layout();
        return;
    }
    // A source/image picked through Open File builds for the Home target
    // selector (a locked host ignores the selector; the host validates).
    if (!home_target_locked_value() && !home_target.empty() &&
        host->active_target() != home_target) {
        std::string select_error;
        if (!host->select_target(home_target, select_error)) {
            home_message = select_error.empty()
                               ? "cannot select target " + home_target
                               : select_error;
            home_message_error = true;
            recompute_layout();
            return;
        }
    }
    running = false;
    session->pause();
    const std::string before = host->active_target();
    std::string error;
    if (host->load_path(path, error)) {
        clear_build_error();
        note_load_result(before);
        home_dirty = true;
        home_selected = -1;
        recompute_layout();
        return;
    }
    if (begin_legacy_prompt()) {
        return;
    }
    if (project_load_confirm_begin()) {
        return;
    }
    if (!error.empty()) {
        home_message = error;
        home_message_error = true;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::home_open_project() {
    home_message.clear();
    home_message_error = false;
    std::string error;
    if (!host->open_project_dialog(error)) {
        if (begin_legacy_prompt()) {
            return;
        }
        if (!error.empty()) {
            home_message = error;
            home_message_error = true;
            recompute_layout();
        }
        return;
    }
    if (project_editor_available()) {
        open_project_editor(0);
    } else {
        home_message = "the project could not be opened";
        home_message_error = true;
        recompute_layout();
    }
}

void DebuggerSurface::Impl::home_new_project() {
    home_message.clear();
    home_message_error = false;
    // The wizard card opens immediately with an empty root: no folder picker
    // runs here and nothing is scanned. CHOOSE FOLDER inside the card is the
    // one folder picker; NEXT refuses until a folder is chosen.
    start_project_wizard({});
}

void DebuggerSurface::Impl::home_select_target(int index) {
    if (home_target_locked_value() || index < 0 ||
        index >= static_cast<int>(home_targets_cache.size())) {
        return;
    }
    const std::string target =
        home_targets_cache[static_cast<std::size_t>(index)];
    if (target == home_target) {
        return;
    }
    std::string error;
    if (!host->select_target(target, error)) {
        home_message = error.empty() ? "cannot select target " + target : error;
        home_message_error = true;
        recompute_layout();
        return;
    }
    home_target = target;
    home_examples_expanded = false;
    home_message.clear();
    home_message_error = false;
    home_dirty = true;
    refresh_home();
}

void DebuggerSurface::Impl::home_open_example(int index) {
    if (index < 0 || index >= static_cast<int>(home_examples_cache.size())) {
        return;
    }
    const TargetCatalogExample example =
        home_examples_cache[static_cast<std::size_t>(index)];
    home_message.clear();
    home_message_error = false;
    error_text.clear();
    if (!home_target_locked_value()) {
        std::string select_error;
        if (!host->select_target(home_target, select_error)) {
            home_message = select_error.empty() ? "cannot select target " + home_target
                                                : select_error;
            home_message_error = true;
            recompute_layout();
            return;
        }
    }
    running = false;
    session->pause();
    const std::string before = host->active_target();
    std::string error;
    const std::string example_path =
        catalog_entry(home_examples_target).catalog.asset_path(example);
    if (host->load_path(example_path, error)) {
        clear_build_error();
        note_load_result(before);
        home_dirty = true;
        home_selected = -1;
        recompute_layout();
        return;
    }
    if (begin_legacy_prompt()) {
        return;
    }
    if (project_load_confirm_begin()) {
        return;
    }
    if (!error.empty()) {
        home_message = error;
        home_message_error = true;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::home_mouse(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.home_quit.contains(event.x, event.y)) {
        quit_requested = true;
        return;
    }
    if (layout.home_open_file.contains(event.x, event.y)) {
        home_open_file();
        return;
    }
    if (layout.home_open_project.contains(event.x, event.y)) {
        home_open_project();
        return;
    }
    if (layout.home_new_project.contains(event.x, event.y)) {
        home_new_project();
        return;
    }
    for (int index = 0; index < layout.home_target_count; ++index) {
        if (layout.home_target_choices[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_select_target(index);
            return;
        }
    }
    for (int index = 0; index < layout.home_example_count; ++index) {
        if (layout.home_examples[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_open_example(index);
            return;
        }
    }
    if (layout.home_examples_all.contains(event.x, event.y)) {
        home_examples_expanded = !home_examples_expanded;
        recompute_layout();
        return;
    }
    for (int index = 0; index < layout.home_row_count; ++index) {
        if (layout.home_row_primary[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_activate(index);
            return;
        }
        if (layout.home_row_secondary[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_edit_project(index);
            return;
        }
        if (layout.home_row_remove[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_remove(index);
            return;
        }
        if (layout.home_rows[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            home_selected = index;
            const HomeRowState& row =
                home_rows_cache[static_cast<std::size_t>(index)];
            if (!row.compatible) {
                home_message =
                    "this entry targets " +
                    (row.entry.target.empty() ? std::string("an unknown model")
                                              : row.entry.target) +
                    "; this debugger cannot open it";
                home_message_error = true;
            } else if (!row.available) {
                home_message =
                    "the newest entry is missing - use LOCATE... or REMOVE";
                home_message_error = true;
            }
            recompute_layout();
            return;
        }
    }
}

bool DebuggerSurface::Impl::home_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        return false;
    }
    if (event.key == platform::key::Up || event.key == platform::key::Down) {
        const int count = layout.home_row_count;
        if (count > 0) {
            if (home_selected < 0) {
                home_selected = 0;
            } else if (event.key == platform::key::Down) {
                home_selected = (home_selected + 1) % count;
            } else {
                home_selected = (home_selected + count - 1) % count;
            }
            recompute_layout();
        }
        return true;
    }
    if (event.key == platform::key::Enter) {
        if (home_selected >= 0) {
            home_activate(home_selected);
        }
        return true;
    }
    if (event.key == platform::key::Delete) {
        if (home_selected >= 0) {
            home_remove(home_selected);
        }
        return true;
    }
    const int character = event_character(event);
    if (is_letter(character, 'P')) {
        home_open_project();
        return true;
    }
    if (is_letter(character, 'N')) {
        home_new_project();
        return true;
    }
    if (is_letter(character, 'O')) {
        home_open_file();
        return true;
    }
    if (is_letter(character, 'Q')) {
        return false;
    }
    return true;
}

void DebuggerSurface::Impl::home_activate(int index) {
    if (index < 0 || index >= static_cast<int>(home_rows_cache.size())) {
        return;
    }
    const HomeRowState& row = home_rows_cache[static_cast<std::size_t>(index)];
    if (!row.compatible) {
        home_continue_recent(index);
        return;
    }
    if (!row.available) {
        // The newest compatible entry is missing: tell the user and open the
        // LOCATE picker; never fall through to a different present row.
        home_message = "the entry is missing - use LOCATE... or REMOVE";
        home_message_error = true;
        home_locate(index);
        recompute_layout();
        return;
    }
    home_continue_recent(index);
}

void DebuggerSurface::Impl::draw_home(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const int left = 64;
    const int right_w = std::min(360, std::max(280, width * 25 / 100));
    const int right_x = width - 64 - right_w;
    const int left_w = std::max(320, right_x - 28 - left);
    const int top = 48;
    const bool locked = home_target_locked_value();
    const std::string target_label =
        locked && !host->active_target().empty() ? host->active_target()
                                                   : home_target;
    const std::string display_target = [&]() {
        if (!target_label.empty()) {
            const CatalogEntry& entry = catalog_entry(target_label);
            if (entry.ok && !entry.catalog.display_name.empty()) {
                return entry.catalog.display_name;
            }
        }
        return upper_text(target_label);
    }();

    // --- Header ---------------------------------------------------------------
    canvas.text(left, top - 4, "START A SESSION", ui::theme::kDim,
                FontRole::MonoSmall);
    canvas.text(left, top + 10, "krdbg", ui::theme::kText, FontRole::UiBold, 3);
    canvas.text(left + Canvas::text_width("krdbg", FontRole::UiBold, 3) + 16,
                top + 36, "KR virtual-machine debugger", ui::theme::kDim,
                FontRole::Ui);
    if (locked) {
        const std::string title = display_target + " debugger";
        const std::string badge = display_target;
        const std::string lock = "target locked";
        int x = right_x + right_w;
        x -= Canvas::text_width(lock, FontRole::MonoSmall);
        canvas.text(x, top + 34, lock, ui::theme::kDim, FontRole::MonoSmall);
        x -= 12 + Canvas::text_width(badge, FontRole::MonoSmall) + 16;
        canvas.fill(Rect{x, top + 31, Canvas::text_width(badge, FontRole::MonoSmall) + 16, 20},
                    ui::theme::kPanelAlt);
        canvas.frame(Rect{x, top + 31, Canvas::text_width(badge, FontRole::MonoSmall) + 16, 20},
                     ui::theme::kAccent);
        canvas.text(x + 8, top + 34, badge, ui::theme::kAccent,
                    FontRole::MonoSmall);
        x -= 10 + Canvas::text_width(title, FontRole::UiBold);
        canvas.text(x, top + 33, title, ui::theme::kText, FontRole::UiBold);
    } else {
        canvas.text(right_x, top + 12, "krdbg_demo", ui::theme::kText,
                    FontRole::UiBold);
        canvas.text(right_x, top + 36, "target selector", ui::theme::kDim,
                    FontRole::MonoSmall);
        for (int index = 0; index < layout.home_target_count; ++index) {
            const Rect chip =
                layout.home_target_choices[static_cast<std::size_t>(index)];
            if (chip.empty()) {
                continue;
            }
            const std::string& id =
                home_targets_cache[static_cast<std::size_t>(index)];
            const bool selected = id == home_target;
            canvas.fill(chip, selected ? ui::theme::kAccent : ui::theme::kPanel);
            canvas.frame(chip, selected ? ui::theme::kAccent : ui::theme::kBorder);
            canvas.text(chip.x + 9, chip.y + 4, upper_text(id),
                        selected ? ui::theme::kBackground : ui::theme::kStats,
                        FontRole::MonoSmall);
        }
    }
    canvas.fill(Rect{left, top + 74, width - 128, 1}, ui::theme::kBorder);

    // --- Recents column -------------------------------------------------------
    const int recent_count = static_cast<int>(home_rows_cache.size());
    int missing_heading_y = -1;
    if (layout.home_row_count == 0) {
        canvas.text(left, top + 98, "RECENT  0", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(left, top + 124,
                    "(no recent files yet - open a file or project to begin)",
                    ui::theme::kDim, FontRole::MonoSmall);
    } else {
        const int first_y = layout.home_rows[0].y;
        canvas.text(left, first_y - 22, "RECENT  " + std::to_string(recent_count),
                    ui::theme::kDim, FontRole::MonoSmall);
        const std::string legend = "LAST 5 UNIQUE - PATH + TARGET";
        canvas.text(left + left_w -
                        Canvas::text_width(legend, FontRole::MonoSmall),
                    first_y - 22, legend, ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    bool seen_missing = false;
    for (int index = 0; index < layout.home_row_count; ++index) {
        const HomeRowState& row = home_rows_cache[static_cast<std::size_t>(index)];
        const Rect rect = layout.home_rows[static_cast<std::size_t>(index)];
        const bool selected = home_selected == index;
        const bool hovered = home_hover == index;
        const bool missing = !row.available;
        if (missing && !seen_missing) {
            seen_missing = true;
            missing_heading_y = rect.y - 22;
            canvas.text(left, missing_heading_y,
                        "MISSING  " + std::to_string(home_missing_count),
                        ui::theme::kDim, FontRole::MonoSmall);
            const std::string note =
                "missing entries stay until you locate or remove them";
            canvas.text(right_x - 20 -
                            Canvas::text_width(note, FontRole::MonoSmall),
                        missing_heading_y, note, ui::theme::kDim,
                        FontRole::MonoSmall);
        }
        canvas.fill(rect, (selected || hovered) ? ui::theme::kPanelAlt
                                                : ui::theme::kPanel);
        if (row.is_continue && !missing) {
            canvas.fill(Rect{rect.x, rect.y, 3, rect.height}, ui::theme::kAccent);
        }
        canvas.frame(rect, (selected || row.is_continue) ? ui::theme::kAccent
                                                         : ui::theme::kBorder);
        const std::string badge = home_kind_badge(row.entry.kind);
        const Color badge_color =
            row.entry.kind == RecentEntryKind::Project
                ? ui::theme::kAccent
                : (row.entry.kind == RecentEntryKind::Source
                       ? ui::theme::kGood
                       : Color{214, 172, 86, 255});
        const Rect badge_rect{rect.x + 16, rect.y + (missing ? 12 : 16),
                              Canvas::text_width(badge, FontRole::MonoSmall) + 14,
                              20};
        canvas.fill(badge_rect, ui::theme::kBackground);
        canvas.frame(badge_rect,
                     row.compatible ? badge_color : ui::theme::kBorder);
        canvas.text(badge_rect.x + 7, badge_rect.y + 3, badge,
                    row.compatible ? badge_color : ui::theme::kDim,
                    FontRole::MonoSmall);

        const std::string name = home_entry_name(row.entry);
        const int name_x = rect.x + 100;
        canvas.text(name_x, rect.y + (missing ? 8 : 12),
                    clip(name, rect.width - 470, FontRole::UiBold),
                    row.compatible ? ui::theme::kText : ui::theme::kDim,
                    FontRole::UiBold);
        if (row.is_continue) {
            const std::string tag =
                missing ? "CONTINUE UNAVAILABLE" : "CONTINUE";
            const int tag_x =
                name_x + Canvas::text_width(clip(name, rect.width - 470,
                                                 FontRole::UiBold),
                                            FontRole::UiBold) + 12;
            const int tag_w =
                Canvas::text_width(tag, FontRole::MonoSmall) + 12;
            const Rect tag_rect{tag_x, rect.y + (missing ? 9 : 13), tag_w, 17};
            if (!missing) {
                canvas.fill(tag_rect, ui::theme::kAccent);
                canvas.text(tag_rect.x + 6, tag_rect.y + 2, tag,
                            ui::theme::kBackground, FontRole::MonoSmall);
            } else {
                canvas.frame(tag_rect, ui::theme::kBad);
                canvas.text(tag_rect.x + 6, tag_rect.y + 2, tag,
                            ui::theme::kBad, FontRole::MonoSmall);
            }
        }
        canvas.text(name_x, rect.y + (missing ? 27 : 33),
                    clip(display_folder(row.entry.path), rect.width - 340,
                         FontRole::MonoSmall),
                    row.compatible ? ui::theme::kDim : ui::theme::kBad,
                    FontRole::MonoSmall);
        // Target badge.
        const std::string target =
            row.entry.target.empty() ? std::string("?") : upper_text(row.entry.target);
        const Rect target_rect{rect.x + rect.width - 330,
                               rect.y + (missing ? 12 : 18),
                               Canvas::text_width(target, FontRole::MonoSmall) + 14,
                               19};
        canvas.fill(target_rect, ui::theme::kPanel);
        canvas.frame(target_rect,
                     row.compatible ? ui::theme::kAccent : ui::theme::kBorder);
        canvas.text(target_rect.x + 7, target_rect.y + 2, target,
                    row.compatible ? ui::theme::kAccent : ui::theme::kDim,
                    FontRole::MonoSmall);
        if (!row.compatible) {
            const std::string note = "other model";
            canvas.text(rect.x + rect.width - 122, rect.y + (missing ? 17 : 23),
                        note, ui::theme::kDim, FontRole::MonoSmall);
        }
        const Rect primary =
            layout.home_row_primary[static_cast<std::size_t>(index)];
        if (!primary.empty()) {
            std::string label;
            if (missing) {
                label = "LOCATE...";
            } else if (row.entry.kind == RecentEntryKind::Project) {
                label = "BUILD & DEBUG";
            } else {
                label = "OPEN";
            }
            const bool primary_highlight =
                !missing && row.entry.kind == RecentEntryKind::Project &&
                row.is_continue;
            if (primary_highlight) {
                canvas.fill(primary, hovered ? ui::theme::kAccent
                                             : ui::theme::kAccent);
                canvas.frame(primary, ui::theme::kAccent);
                const int tw = Canvas::text_width(label, FontRole::Ui);
                canvas.text(primary.x + (primary.width - tw) / 2,
                            primary.y + (primary.height -
                                         Canvas::text_height(FontRole::Ui)) / 2,
                            label, ui::theme::kBackground, FontRole::Ui);
            } else if (missing) {
                canvas.fill(primary, ui::theme::kPanel);
                canvas.frame(primary, hovered ? ui::theme::kAccent
                                              : ui::theme::kBorder);
                const int tw = Canvas::text_width(label, FontRole::MonoSmall);
                canvas.text(primary.x + (primary.width - tw) / 2,
                            primary.y + 6, label, ui::theme::kText,
                            FontRole::MonoSmall);
            } else {
                draw_chooser_button(canvas, primary, label, hovered);
            }
        }
        const Rect secondary =
            layout.home_row_secondary[static_cast<std::size_t>(index)];
        if (!secondary.empty() && !missing) {
            canvas.text(secondary.x, secondary.y + 6, "EDIT PROJECT...",
                        hovered ? ui::theme::kAccent : ui::theme::kStats,
                        FontRole::MonoSmall);
        }
        const Rect remove =
            layout.home_row_remove[static_cast<std::size_t>(index)];
        if (!remove.empty()) {
            canvas.fill(remove, ui::theme::kPanel);
            canvas.frame(remove, hovered ? ui::theme::kBad : ui::theme::kBorder);
            const int tw = Canvas::text_width("REMOVE", FontRole::MonoSmall);
            canvas.text(remove.x + (remove.width - tw) / 2, remove.y + 7,
                        "REMOVE", ui::theme::kBad, FontRole::MonoSmall);
        }
    }

    // --- Right column: START SOMETHING card -----------------------------------
    const int start_y = top + 66;
    const int start_h = 172;
    const Rect start_card{right_x, start_y, right_w, start_h};
    canvas.fill(start_card, ui::theme::kPanel);
    canvas.frame(start_card, ui::theme::kBorder);
    canvas.text(right_x + 16, start_y + 12, "START SOMETHING", ui::theme::kDim,
                FontRole::MonoSmall);
    {
        const Rect open_file = layout.home_open_file;
        canvas.fill(open_file, ui::theme::kAccent);
        canvas.frame(open_file, ui::theme::kAccent);
        canvas.text(open_file.x + 14, open_file.y + 10, "Open File...",
                    ui::theme::kBackground, FontRole::UiBold);
        const std::string key = "O";
        canvas.text(open_file.x + open_file.width - 24, open_file.y + 11, key,
                    ui::theme::kBackground, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.home_open_project, "Open Project...",
                        false);
    draw_chooser_button(canvas, layout.home_new_project, "New Project...", false);
    {
        const std::string key_p = "P";
        const std::string key_n = "N";
        canvas.text(layout.home_open_project.x + layout.home_open_project.width - 22,
                    layout.home_open_project.y + 8, key_p, ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(layout.home_new_project.x + layout.home_new_project.width - 22,
                    layout.home_new_project.y + 8, key_n, ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    canvas.text(right_x + 16, start_y + 136,
                clip("One picker opens C/C++/assembly sources, kr32/kr216/kr232 "
                     "images, or a target project file.",
                     right_w - 32, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);

    // --- EXAMPLES card --------------------------------------------------------
    const int examples_y = start_y + start_h + 14;
    const int examples_h = 186;
    const Rect examples_card{right_x, examples_y, right_w, examples_h};
    canvas.fill(examples_card, ui::theme::kPanel);
    canvas.frame(examples_card, ui::theme::kBorder);
    canvas.text(right_x + 16, examples_y + 14,
                "EXAMPLES - " + display_target, ui::theme::kDim,
                FontRole::MonoSmall);
    if (layout.home_example_count == 0) {
        canvas.text(right_x + 16, examples_y + 48,
                    "(no catalog examples for this target)", ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    for (int index = 0; index < layout.home_example_count; ++index) {
        const Rect row = layout.home_examples[static_cast<std::size_t>(index)];
        const TargetCatalogExample& example =
            home_examples_cache[static_cast<std::size_t>(index)];
        canvas.text(row.x + 6, row.y + 3, ">", ui::theme::kAccent,
                    FontRole::MonoSmall);
        canvas.text(row.x + 22, row.y + 3,
                    clip(example.label, row.width - 80, FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        const std::string id = home_target;
        canvas.text(row.x + row.width -
                        Canvas::text_width(id, FontRole::MonoSmall) - 6,
                    row.y + 3, id, ui::theme::kDim, FontRole::MonoSmall);
    }
    if (!home_examples_cache.empty()) {
        canvas.text(layout.home_examples_all.x + 6,
                    layout.home_examples_all.y + 4,
                    home_examples_expanded ? "Fewer examples" : "All examples ->",
                    ui::theme::kAccent, FontRole::MonoSmall);
    }

    // --- Target context card --------------------------------------------------
    const int target_y = examples_y + examples_h + 14;
    const int target_h = locked ? 126 : 104;
    const Rect target_card{right_x, target_y, right_w, target_h};
    canvas.fill(target_card, ui::theme::kPanel);
    canvas.frame(target_card, ui::theme::kBorder);
    if (locked) {
        canvas.text(right_x + 16, target_y + 12,
                    display_target + " debugger", ui::theme::kText,
                    FontRole::UiBold);
        const Rect fixed_badge{right_x + right_w - 100, target_y + 12, 86, 18};
        canvas.fill(fixed_badge, ui::theme::kPanelAlt);
        canvas.frame(fixed_badge, ui::theme::kAccent);
        canvas.text(fixed_badge.x + 6, fixed_badge.y + 2, "FIXED TARGET",
                    ui::theme::kAccent, FontRole::MonoSmall);
        const std::string text =
            "This executable opens " + display_target +
            " projects, sources and images only. Use krdbg_demo to choose "
            "between KR32, KR216 and KR232.";
        const std::vector<std::string> lines =
            wrap_log_lines(text, right_w - 32, FontRole::MonoSmall);
        int y = target_y + 42;
        for (const std::string& line : lines) {
            if (y > target_y + target_h - 16) {
                break;
            }
            canvas.text(right_x + 16, y, line, ui::theme::kDim,
                        FontRole::MonoSmall);
            y += 16;
        }
    } else {
        canvas.text(right_x + 16, target_y + 12, "TARGET - CHOOSE ONE",
                    ui::theme::kDim, FontRole::MonoSmall);
        canvas.text(right_x + 16, target_y + 36,
                    clip("krdbg_demo opens all three models. The selector above "
                         "sets the target for source builds, examples and new "
                         "projects; a loaded image or project makes its target "
                         "authoritative.",
                         right_w - 32, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
        canvas.text(right_x + 16, target_y + target_h - 42,
                    "current: " + home_target, ui::theme::kStats,
                    FontRole::MonoSmall);
    }

    // --- Footer ---------------------------------------------------------------
    const int footer_y = height - 32;
    canvas.fill(Rect{left, height - 54, width - 128, 1}, ui::theme::kBorder);
    const std::string hints =
        "UP/DOWN select   ENTER continue / open   O open file   P open project   "
        "N new   Q quit";
    canvas.text(left, footer_y, hints, ui::theme::kDim, FontRole::MonoSmall);
    const std::string note =
        "Recents are saved to your krdbg settings - missing entries stay until "
        "you locate or remove them";
    const int note_w = Canvas::text_width(note, FontRole::MonoSmall);
    if (left + Canvas::text_width(hints, FontRole::MonoSmall) + 30 <
        width - 64 - 80 - note_w) {
        canvas.text(width - 64 - 80 - note_w, footer_y, note, ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    {
        const Rect quit = layout.home_quit;
        canvas.fill(quit, ui::theme::kPanel);
        canvas.frame(quit, ui::theme::kBorder);
        canvas.text(quit.x + 10, quit.y + 4, "QUIT", ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    if (!home_message.empty()) {
        canvas.text(left, height - 74,
                    clip(home_message, width - 128 - 100, FontRole::MonoSmall),
                    home_message_error ? ui::theme::kBad : ui::theme::kAccent,
                    FontRole::MonoSmall);
    }
}

void DebuggerSurface::Impl::layout_project_wizard() {
    // Reset first so a closed wizard (or a page change) leaves no stale
    // rectangles.
    layout.wizard_panel = Rect{};
    layout.wizard_choose_folder = Rect{};
    layout.wizard_name = Rect{};
    layout.wizard_description = Rect{};
    layout.wizard_back = Rect{};
    layout.wizard_next = Rect{};
    layout.wizard_cancel = Rect{};
    layout.wizard_add_files = Rect{};
    layout.wizard_review_area = Rect{};
    for (Rect& rect : layout.wizard_source_rows) {
        rect = Rect{};
    }
    for (Rect& rect : layout.wizard_target_rows) {
        rect = Rect{};
    }
    layout.wizard_source_count = 0;
    layout.wizard_target_count = 0;
    wizard_frame = WizardFrame{};
    if (!wizard.open) {
        return;
    }

    // Scaled text metrics: every pitch, field height, button height and wrapped
    // line below is derived from these, never from a 100%-only constant.
    const int mono_h = Canvas::text_height(FontRole::MonoSmall);
    const int ui_h = Canvas::text_height(FontRole::Ui);
    const int bold_h = Canvas::text_height(FontRole::UiBold);
    const int line = std::max(row_height(), mono_h + 6);
    const int field_h = std::max(26, mono_h + 9);
    const int button_h = std::max(28, ui_h + 10);
    const int chip_h = std::max(26, mono_h + 6);
    const int gap = std::max(7, mono_h / 3);
    const int top_pad = 14;
    const int side_pad = 28;
    const int bottom_pad = 10;
    const int title_h = bold_h * 2;
    const int header_rule_off = top_pad + title_h + 8;
    const int body_off = header_rule_off + 1 + 12;
    const int footer_gap = std::max(8, gap + 2);

    const int card_w = std::min(std::max(620, width * 56 / 100), width - 80);
    const int inner = card_w - 2 * side_pad;
    const int label_w =
        std::max({Canvas::text_width("FOLDER", FontRole::MonoSmall),
                  Canvas::text_width("NAME", FontRole::MonoSmall),
                  Canvas::text_width("DESCRIPTION", FontRole::MonoSmall),
                  Canvas::text_width("TARGET", FontRole::MonoSmall),
                  Canvas::text_width("BUILD ROOT", FontRole::MonoSmall),
                  Canvas::text_width("PROJECT FILE", FontRole::MonoSmall)}) +
        std::max(12, mono_h / 2);
    const int value_x_off = side_pad + label_w;
    const int value_w = std::max(80, inner - label_w);
    const int available_h = std::max(240, height - 8);
    const int min_card_h = std::min(520, available_h);

    const auto wrapped = [&](std::string_view text) {
        std::vector<std::string> rows =
            wrap_log_lines(text, std::max(40, inner), FontRole::MonoSmall);
        if (rows.empty()) {
            rows.emplace_back();
        }
        return rows;
    };

    // The hint/error line is bottom-aligned above the footer buttons; it wraps
    // so a long mistake message never leaves the card.
    const std::string hint_text =
        wizard.error.empty()
            ? "Enter: " + std::string(wizard_primary_label()) + ".  Esc: cancel."
            : "error: " + wizard.error;
    std::vector<std::string> hint_lines = wrapped(hint_text);
    int hint_h = static_cast<int>(hint_lines.size()) * line;
    int footer_block_h = hint_h + 6 + button_h + bottom_pad;

    // ---- Page geometry (offsets from the card top) -------------------------
    int card_h = min_card_h;
    int folder_row_off = 0;
    int folder_row_h = 0;
    int name_row_off = 0;
    int description_row_off = 0;
    int target_row_off = 0;
    int target_desc_off = 0;
    int build_root_off = 0;
    int build_note_off = 0;
    int preview_row_off = 0;
    int preview_note_off = 0;
    std::vector<std::string> target_desc;
    Color target_desc_color = ui::theme::kDim;
    std::vector<std::string> build_note_rows;
    std::vector<std::string> preview_note_rows;
    struct ChipPlacement {
        int index = 0;
        int x = 0;
        int y = 0;
        int w = 0;
    };
    std::vector<ChipPlacement> chips;
    const std::string choose_label = "CHOOSE FOLDER";
    const int choose_w =
        std::max(110, Canvas::text_width(choose_label, FontRole::Ui) + 28);
    int sources_header_off = 0;
    int add_files_off = 0;
    int source_y0_off = 0;
    int review_top_off = 0;
    int instruction_off = 0;
    int source_h = 0;
    int source_pitch = 0;
    int source_visible = 0;
    int review_h = 0;
    std::vector<std::string> review_rows;
    std::vector<std::string> instruction_rows;
    std::vector<std::string> empty_rows;
    const int target_total = std::min(
        static_cast<int>(wizard.targets.size()),
        static_cast<int>(layout.wizard_target_rows.size()));
    const auto chip_width = [&](const std::string& text) {
        return std::max(
            72, Canvas::text_width(text, FontRole::MonoSmall) + 20);
    };
    // Adaptive chip text: prefer the model's display name, but drop it when the
    // row would not fit the value column (e.g. 120% at the minimum window).
    bool chip_compact = false;
    {
        int total = 0;
        for (int index = 0; index < target_total; ++index) {
            total += chip_width(wizard_target_row_text(index, false)) +
                     (index == 0 ? 0 : 6);
        }
        chip_compact = total > value_w;
    }
    wizard.target_chip_compact = chip_compact;
    std::vector<std::string> target_row_texts;
    for (int index = 0; index < target_total; ++index) {
        target_row_texts.push_back(
            wizard_target_row_text(index, chip_compact));
    }

    if (wizard.page == 0) {
        int rel = body_off;
        folder_row_h = std::max(line, button_h);
        folder_row_off = rel;
        rel += folder_row_h + gap;
        name_row_off = rel;
        rel += field_h + gap;
        description_row_off = rel;
        rel += field_h + gap;
        target_row_off = rel;
        // Compact chips flow left-to-right from the value column and wrap to the
        // inner width when the rows do not fit (e.g. 120% at the minimum window).
        int chip_x = value_x_off;
        int chip_y = 0;
        for (int index = 0; index < target_total; ++index) {
            const int chip_w = chip_width(
                target_row_texts[static_cast<std::size_t>(index)]);
            if (chip_x + chip_w > side_pad + inner && chip_x > value_x_off) {
                chip_x = value_x_off;
                chip_y += chip_h + 6;
            }
            chips.push_back(ChipPlacement{index, chip_x, chip_y, chip_w});
            chip_x += chip_w + 6;
        }
        const int selector_h = chips.empty() ? line : chip_y + chip_h;
        rel += selector_h + 4;
        if (target_total == 0) {
            target_desc = wrapped(
                "(no target catalog is installed; install a target catalog "
                "before creating a project)");
            target_desc_color = ui::theme::kBad;
        } else if (host->target_locked()) {
            const std::string selected = wizard_selected_target();
            const CatalogEntry& entry = catalog_entry(selected);
            const std::string display =
                entry.ok && !entry.catalog.display_name.empty()
                    ? entry.catalog.display_name
                    : upper_text(selected);
            target_desc = wrapped(
                "This debugger is locked to " + display +
                "; the project builds for that target and the selector is "
                "read-only. Save As can retarget the project later.");
        } else {
            target_desc = wrapped(
                "One target per project. Choose the installed catalog the "
                "project builds for; Save As can retarget it later.");
        }
        target_desc_off = rel;
        rel += static_cast<int>(target_desc.size()) * line + gap;
        build_root_off = rel;
        rel += line + 2;
        build_note_rows =
            wrapped("Build artifacts stay under the project folder.");
        build_note_off = rel;
        rel += static_cast<int>(build_note_rows.size()) * line + gap;
        preview_row_off = rel;
        rel += line + 2;
        preview_note_rows = wrapped(
            "The target's project extension is written at the folder root.");
        preview_note_off = rel;
        rel += static_cast<int>(preview_note_rows.size()) * line + gap;
        int required = rel + footer_gap + footer_block_h;
        if (required > available_h && hint_lines.size() > 1) {
            // Tight height: keep the error/hint to one clipped inner-width line
            // rather than let a wrapped banner collide with the form above.
            hint_lines = {clip(hint_text, std::max(40, inner),
                               FontRole::MonoSmall)};
            hint_h = line;
            footer_block_h = hint_h + 6 + button_h + bottom_pad;
            required = rel + footer_gap + footer_block_h;
        }
        card_h = std::clamp(required, min_card_h, available_h);
    } else {
        int rel = body_off;
        sources_header_off = rel;
        rel += line + 6;
        add_files_off = rel;
        rel += button_h + 8;
        source_y0_off = rel;
        source_h = std::max(22, mono_h + 4);
        source_pitch = source_h + 2;
        const int count = static_cast<int>(wizard.sources.size());
        empty_rows = wrapped(
            "(no sources added yet; use ADD FILES... to choose source files "
            "inside the project folder)");
        const std::vector<std::string> review_lines =
            wizard_review_lines();
        for (const std::string& review_line : review_lines) {
            const std::vector<std::string> rows = wrapped(review_line);
            review_rows.insert(review_rows.end(), rows.begin(), rows.end());
        }
        review_h = line + 4 + static_cast<int>(review_rows.size()) * line;
        instruction_rows = wrapped(
            "Click a file, or Space, to include or exclude it; CREATE opens "
            "the editor on the Build card.");
        const int instruction_h =
            static_cast<int>(instruction_rows.size()) * line;
        // Fixed height of everything except the source-list window.
        const auto base_fixed_for = [&](int review_line_count) {
            return body_off + (line + 6) + (button_h + 8) + gap +
                   (line + 4 + review_line_count * line) + gap +
                   instruction_h + 2 + hint_h + 8 + button_h + bottom_pad;
        };
        int base_fixed = base_fixed_for(
            static_cast<int>(review_rows.size()));
        if (hint_lines.size() > 1 &&
            base_fixed +
                    (count == 0 ? static_cast<int>(empty_rows.size()) * line
                                : source_pitch) >
                available_h) {
            // Tight height: clip the error/hint to one inner-width line first;
            // that often frees enough room for the wrapped review facts to fit.
            hint_lines = {clip(hint_text, std::max(40, inner),
                               FontRole::MonoSmall)};
            hint_h = line;
            footer_block_h = hint_h + 6 + button_h + bottom_pad;
            base_fixed = base_fixed_for(
                static_cast<int>(review_rows.size()));
        }
        // Reflow: when the wrapped facts would leave no room for even one
        // source row (e.g. 120% at the minimum window), show each review fact
        // clipped to its single inner-width row instead. Every fact stays
        // visible and the block's height becomes one line per fact.
        const int minimum_with_source =
            base_fixed +
            (count == 0 ? static_cast<int>(empty_rows.size()) * line
                        : source_pitch);
        if (minimum_with_source > available_h) {
            review_rows.clear();
            for (const std::string& review_line : review_lines) {
                // Keep the fact's label column and elide the value from the
                // left, so a long path still shows its distinctive file/folder
                // name inside the one-line row.
                const std::size_t label_end =
                    review_line.find_first_not_of(' ');
                const std::size_t value_start =
                    label_end == std::string::npos
                        ? std::string::npos
                        : review_line.find_first_not_of(' ', label_end);
                if (value_start == std::string::npos) {
                    review_rows.push_back(
                        clip(review_line, std::max(40, inner),
                             FontRole::MonoSmall));
                    continue;
                }
                const std::string label_part =
                    review_line.substr(0, value_start);
                const std::string value = review_line.substr(value_start);
                const int label_width =
                    Canvas::text_width(label_part, FontRole::MonoSmall);
                review_rows.push_back(
                    label_part +
                    clip_left(value, std::max(24, inner - label_width),
                              FontRole::MonoSmall));
            }
            review_h = line + 4 +
                       static_cast<int>(review_rows.size()) * line;
            base_fixed =
                base_fixed_for(static_cast<int>(review_rows.size()));
        }
        if (count == 0 &&
            base_fixed + static_cast<int>(empty_rows.size()) * line >
                available_h) {
            // Reflow the no-files notice to its shorter one-line form when the
            // full wording would collide with the footer at a tight height.
            empty_rows = wrapped(
                "(no sources added yet; use ADD FILES...)");
        }
        const int desired_rows = count == 0 ? 0 : std::clamp(count, 1, 9);
        const int desired_h =
            base_fixed +
            (count == 0 ? static_cast<int>(empty_rows.size()) * line
                        : desired_rows * source_pitch);
        card_h = std::clamp(desired_h, min_card_h, available_h);
        const int budget = card_h - base_fixed;
        if (count == 0) {
            source_visible = 0;
        } else {
            source_visible =
                std::clamp(budget / std::max(1, source_pitch), 1, 9);
            source_visible = std::min(source_visible, count);
        }
        wizard.source_scroll =
            std::clamp(wizard.source_scroll, 0,
                       std::max(0, count - source_visible));
        rel = source_y0_off +
              (count == 0
                   ? static_cast<int>(empty_rows.size()) * line
                   : source_visible * source_pitch) +
              gap;
        review_top_off = rel;
        rel += review_h + gap;
        instruction_off = rel;
    }

    // ---- Absolute frame ----------------------------------------------------
    wizard_frame.card_w = card_w;
    wizard_frame.card_h = card_h;
    wizard_frame.card_x = (width - card_w) / 2;
    wizard_frame.card_y = (height - card_h) / 2;
    wizard_frame.left = wizard_frame.card_x + side_pad;
    wizard_frame.inner = inner;
    wizard_frame.header_rule_y = wizard_frame.card_y + header_rule_off;
    wizard_frame.footer_y =
        wizard_frame.card_y + card_h - bottom_pad - button_h;
    wizard_frame.source_y0 = wizard_frame.card_y + source_y0_off;
    wizard_frame.source_pitch = source_pitch;
    wizard_frame.source_h = source_h;
    wizard_frame.source_visible = source_visible;
    wizard_frame.review_top = wizard_frame.card_y + review_top_off;
    layout.wizard_panel =
        Rect{wizard_frame.card_x, wizard_frame.card_y, card_w, card_h};
    const int card_x = wizard_frame.card_x;
    const int card_y = wizard_frame.card_y;
    const int left = wizard_frame.left;
    const int footer_y = wizard_frame.footer_y;
    const int hint_y = footer_y - 6 - hint_h;
    const int x_value = card_x + value_x_off;

    const auto add_line = [&](int x, int y, std::string text, Color color,
                              FontRole role = FontRole::MonoSmall,
                              int scale = 1) {
        if (text.empty()) {
            return;
        }
        wizard_frame.lines.push_back(
            WizardLine{x, y, std::move(text), color, role, scale});
    };
    // Header.
    add_line(left, card_y + top_pad, "NEW PROJECT", ui::theme::kText,
             FontRole::UiBold, 2);
    const std::string page_label =
        wizard.page == 0 ? "1/2  PROJECT" : "2/2  SOURCES";
    add_line(left + inner -
                 Canvas::text_width(page_label, FontRole::MonoSmall),
             card_y + top_pad + (title_h - mono_h) / 2, page_label,
             ui::theme::kDim);

    // Footer buttons.
    const auto wizard_button_width = [&](std::string_view label) {
        return std::max(96, Canvas::text_width(label, FontRole::Ui) + 28);
    };
    const int cancel_w = wizard_button_width("CANCEL");
    layout.wizard_cancel =
        Rect{left + inner - cancel_w, footer_y, cancel_w, button_h};
    const int primary_w = wizard_button_width(wizard_primary_label());
    layout.wizard_next = Rect{layout.wizard_cancel.x - 12 - primary_w,
                              footer_y, primary_w, button_h};
    if (wizard.page == 1) {
        layout.wizard_back =
            Rect{layout.wizard_next.x - 12 - 96, footer_y, 96, button_h};
    }

    if (wizard.page == 0) {
        // FOLDER.
        add_line(left, card_y + folder_row_off + (folder_row_h - mono_h) / 2,
                 "FOLDER", ui::theme::kDim);
        layout.wizard_choose_folder =
            Rect{left + inner - choose_w,
                 card_y + folder_row_off + (folder_row_h - button_h) / 2,
                 choose_w, button_h};
        const int folder_text_w =
            std::max(0, value_w - choose_w - 10);
        add_line(x_value,
                 card_y + folder_row_off + (folder_row_h - mono_h) / 2,
                 clip(display_folder(wizard.root), folder_text_w,
                      FontRole::MonoSmall),
                 ui::theme::kText);
        // NAME.
        add_line(left, card_y + name_row_off + (field_h - mono_h) / 2,
                 "NAME", ui::theme::kDim);
        layout.wizard_name =
            Rect{x_value, card_y + name_row_off, value_w, field_h};
        add_line(layout.wizard_name.x + 8,
                 layout.wizard_name.y + (field_h - mono_h) / 2,
                 clip(wizard.name, value_w - 16, FontRole::MonoSmall),
                 ui::theme::kText);
        // DESCRIPTION.
        add_line(left,
                 card_y + description_row_off + (field_h - mono_h) / 2,
                 "DESCRIPTION", ui::theme::kDim);
        layout.wizard_description =
            Rect{x_value, card_y + description_row_off, value_w, field_h};
        add_line(layout.wizard_description.x + 8,
                 layout.wizard_description.y + (field_h - mono_h) / 2,
                 clip(wizard.description, value_w - 16,
                      FontRole::MonoSmall),
                 ui::theme::kText);
        // TARGET selector chips.
        const int chip_text_y =
            card_y + target_row_off +
            (chips.empty() ? (line - mono_h) / 2 : (chip_h - mono_h) / 2);
        add_line(left, chip_text_y, "TARGET",
                 wizard.field == 2 && !chips.empty() &&
                         !host->target_locked()
                     ? ui::theme::kAccent
                     : ui::theme::kDim);
        for (const ChipPlacement& chip : chips) {
            const Rect rect{x_value + (chip.x - value_x_off),
                            card_y + target_row_off + chip.y, chip.w,
                            chip_h};
            layout.wizard_target_rows[static_cast<std::size_t>(chip.index)] =
                rect;
            const bool selected = chip.index == wizard.target_cursor;
            add_line(rect.x + 10, rect.y + (chip_h - mono_h) / 2,
                     target_row_texts[static_cast<std::size_t>(chip.index)],
                     selected && !host->target_locked()
                         ? ui::theme::kText
                         : ui::theme::kDim);
        }
        layout.wizard_target_count = target_total;
        int desc_y = card_y + target_desc_off;
        for (const std::string& text : target_desc) {
            add_line(left, desc_y, text, target_desc_color);
            desc_y += line;
        }
        // BUILD ROOT.
        add_line(left, card_y + build_root_off + (line - mono_h) / 2,
                 "BUILD ROOT", ui::theme::kDim);
        add_line(x_value, card_y + build_root_off + (line - mono_h) / 2,
                 clip(host_path(project::kDefaultBuildRoot), value_w,
                      FontRole::MonoSmall),
                 ui::theme::kText);
        int note_y = card_y + build_note_off;
        for (const std::string& text : build_note_rows) {
            add_line(left, note_y, text, ui::theme::kDim);
            note_y += line;
        }
        // PROJECT FILE preview.
        add_line(left, card_y + preview_row_off + (line - mono_h) / 2,
                 "PROJECT FILE", ui::theme::kDim);
        add_line(x_value, card_y + preview_row_off + (line - mono_h) / 2,
                 clip(wizard_project_file_preview(), value_w,
                      FontRole::MonoSmall),
                 ui::theme::kText);
        note_y = card_y + preview_note_off;
        for (const std::string& text : preview_note_rows) {
            add_line(left, note_y, text, ui::theme::kDim);
            note_y += line;
        }
    } else {
        // SOURCES header + count + ADD FILES.
        const std::string count_text =
            std::to_string(wizard_selected_source_count()) + " / " +
            std::to_string(wizard.sources.size()) + " selected";
        add_line(left,
                 card_y + sources_header_off + (line - mono_h) / 2,
                 "SOURCES", ui::theme::kDim);
        add_line(left + inner -
                     Canvas::text_width(count_text, FontRole::MonoSmall),
                 card_y + sources_header_off + (line - mono_h) / 2,
                 count_text, ui::theme::kStats);
        const int add_w = std::max(
            130, Canvas::text_width("+ ADD FILES...", FontRole::Ui) + 28);
        layout.wizard_add_files =
            Rect{left, card_y + add_files_off, add_w, button_h};
        const std::vector<std::string> source_rows = wizard_source_rows();
        if (wizard.sources.empty()) {
            int ey = card_y + source_y0_off;
            for (const std::string& text : empty_rows) {
                add_line(left, ey, text, ui::theme::kDim);
                ey += line;
            }
        } else {
            const int y0 = card_y + source_y0_off;
            for (int index = 0; index < source_visible; ++index) {
                const int source_index = wizard.source_scroll + index;
                if (source_index >=
                    static_cast<int>(wizard.sources.size())) {
                    break;
                }
                layout.wizard_source_rows[static_cast<std::size_t>(index)] =
                    Rect{left, y0 + index * source_pitch, inner, source_h};
                add_line(
                    left + 8,
                    layout.wizard_source_rows[static_cast<std::size_t>(index)]
                            .y +
                        (source_h - mono_h) / 2,
                    clip(source_rows[static_cast<std::size_t>(source_index)],
                         inner - 16, FontRole::MonoSmall),
                    wizard.sources[static_cast<std::size_t>(source_index)]
                            .selected
                        ? ui::theme::kText
                        : ui::theme::kDim);
            }
            layout.wizard_source_count = source_visible;
        }
        // REVIEW block.
        int ry = card_y + review_top_off;
        add_line(left, ry + (line - mono_h) / 2, "REVIEW", ui::theme::kDim);
        ry += line + 4;
        for (const std::string& text : review_rows) {
            add_line(left, ry, text, ui::theme::kText);
            ry += line;
        }
        layout.wizard_review_area =
            Rect{left, card_y + review_top_off, inner, review_h};
        int iy = card_y + instruction_off;
        for (const std::string& text : instruction_rows) {
            add_line(left, iy, text, ui::theme::kDim);
            iy += line;
        }
    }

    // Bottom hint/error line, identical on both pages.
    int hint_line_y = hint_y;
    for (const std::string& text : hint_lines) {
        add_line(left, hint_line_y, text,
                 wizard.error.empty() ? ui::theme::kDim : ui::theme::kBad);
        hint_line_y += line;
    }
}

const char* DebuggerSurface::Impl::wizard_primary_label() const {
    return wizard.page == 1 ? "CREATE" : "NEXT";
}

void DebuggerSurface::Impl::start_project_wizard(std::string root) {
    wizard = ProjectWizardState{};
    wizard.open = true;
    wizard.root = std::move(root);
    // An empty root (Home / PROJECT picker's New Project) starts with an empty
    // name too, so the card shows the <folder>/<name> placeholders until a
    // folder is chosen; a preselected root keeps its leaf name.
    wizard.name =
        wizard.root.empty() ? std::string() : project_leaf_name(wizard.root);
    wizard.page = 0;
    wizard.field = 0;
    wizard.targets = available_targets();
    const std::string active = host->active_target();
    const auto found = std::find(wizard.targets.begin(), wizard.targets.end(),
                                 active);
    if (found != wizard.targets.end()) {
        wizard.target_cursor =
            static_cast<int>(found - wizard.targets.begin());
    } else {
        const auto preferred =
            std::find(wizard.targets.begin(), wizard.targets.end(), "kr232");
        wizard.target_cursor =
            preferred == wizard.targets.end()
                ? 0
                : static_cast<int>(preferred - wizard.targets.begin());
    }
    // Sources start empty: choosing a folder never scans it. Only the Sources
    // page's ADD FILES multi-select adds exactly the files the user picked.
    wizard_clear_sources();
    home_dirty = true;
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_clear_sources() {
    wizard.sources.clear();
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

std::string DebuggerSurface::Impl::wizard_selected_target() const {
    if (wizard.targets.empty()) {
        return {};
    }
    const int cursor = std::clamp(
        wizard.target_cursor, 0,
        static_cast<int>(wizard.targets.size()) - 1);
    return wizard.targets[static_cast<std::size_t>(cursor)];
}

std::vector<std::string> DebuggerSurface::Impl::wizard_source_rows() const {
    std::vector<std::string> rows;
    for (const ProjectWizardState::SourceRow& source : wizard.sources) {
        rows.push_back(std::string(source.selected ? "[x] " : "[ ] ") +
                       source.path);
    }
    return rows;
}

std::string DebuggerSurface::Impl::wizard_target_row_text(int index,
                                                          bool compact) const {
    if (index < 0 || index >= static_cast<int>(wizard.targets.size())) {
        return {};
    }
    const std::string& id = wizard.targets[static_cast<std::size_t>(index)];
    const CatalogEntry& entry = catalog_entry(id);
    const std::string display =
        entry.ok && !entry.catalog.display_name.empty()
            ? entry.catalog.display_name
            : upper_text(id);
    if (host->target_locked()) {
        // Fixed/read-only: no radio choice, one target for this executable.
        return compact ? id + "  (fixed)" : id + "  " + display + "  (fixed)";
    }
    const std::string prefix =
        index == wizard.target_cursor ? "(o) " : "( ) ";
    return compact ? prefix + id : prefix + id + "  " + display;
}

std::vector<std::string> DebuggerSurface::Impl::wizard_target_rows() const {
    std::vector<std::string> rows;
    for (int index = 0; index < static_cast<int>(wizard.targets.size());
         ++index) {
        rows.push_back(wizard_target_row_text(index,
                                              wizard.target_chip_compact));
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
    ensure_auto_external_entries(model, wizard.root, model.sources);
    const std::string target = wizard_selected_target();
    model.target = target;
    if (!target.empty()) {
        const CatalogEntry& entry = catalog_entry(target);
        if (entry.ok) {
            if (!entry.catalog.default_optimization.empty()) {
                model.optimization = entry.catalog.default_optimization;
            }
            project::apply_catalog_defaults(model, entry.catalog);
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
    rows.push_back("target    " + (model.target.empty() ? "(none)" : model.target));
    if (!model.target.empty()) {
        rows.push_back("project   " +
                       project::project_file_name(name, model.target) +
                       " at the folder root");
        rows.push_back("artifact  " + project::resolve_output(model, wizard.root));
    }
    return rows;
}

std::string DebuggerSurface::Impl::wizard_project_file_preview() const {
    const std::string target = wizard_selected_target();
    const std::string folder =
        wizard.root.empty() ? std::string("<folder>")
                            : display_folder(wizard.root);
    const std::string name =
        wizard.name.empty() ? std::string("<name>") : wizard.name;
    const std::string file =
        target.empty() ? name + ".<target>.proj"
                       : project::project_file_name(name, target);
    return folder + "/" + file;
}

void DebuggerSurface::Impl::wizard_toggle_source(int index) {
    if (index < 0 || index >= static_cast<int>(wizard.sources.size())) {
        return;
    }
    wizard.sources[static_cast<std::size_t>(index)].selected =
        !wizard.sources[static_cast<std::size_t>(index)].selected;
    wizard.error.clear();
}

void DebuggerSurface::Impl::wizard_select_target(int index) {
    if (index < 0 || index >= static_cast<int>(wizard.targets.size())) {
        return;
    }
    // A target-locked VM host shows its one target as a fixed, read-only chip:
    // neither a click nor a key can retarget the project.
    if (host->target_locked()) {
        return;
    }
    wizard.target_cursor = index;
    wizard.error.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_add_sources() {
    std::vector<std::string> files;
    std::string error;
    if (!host->choose_source_files_dialog(files, error, wizard.root)) {
        if (!error.empty()) {
            wizard.error = error;
            recompute_layout();
        }
        return;
    }
    int added = 0;
    int unsupported = 0;
    const CatalogEntry& target_entry =
        catalog_entry(wizard_selected_target());
    for (const std::string& file : files) {
        std::string relative = portable_path_from_root(wizard.root, file);
        if (relative.empty()) {
            continue;
        }
        if (target_entry.ok &&
            !target_entry.catalog.supports_source_extension(relative)) {
            ++unsupported;
            continue;
        }
        const bool known = std::any_of(
            wizard.sources.begin(), wizard.sources.end(),
            [&relative](const ProjectWizardState::SourceRow& row) {
                return row.path == relative;
            });
        if (known) {
            continue;
        }
        ProjectWizardState::SourceRow row;
        row.path = relative;
        row.selected = true;
        wizard.sources.push_back(std::move(row));
        ++added;
    }
    if (added == 0) {
        if (unsupported > 0) {
            wizard.error = "files: the selected file has an extension this "
                           "target does not accept as a source";
        } else {
            wizard.error = "files: the selected file is already listed";
        }
    } else {
        wizard.error.clear();
    }
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_choose_folder() {
    std::string root;
    std::string error;
    if (!host->choose_new_project_folder(root, error)) {
        if (!error.empty()) {
            wizard.error = error;
            recompute_layout();
        }
        return;
    }
    const bool keep_name = !wizard.name.empty() && !wizard.name_pristine;
    const std::string previous_root = wizard.root;
    wizard.root = std::move(root);
    if (!keep_name) {
        wizard.name = project_leaf_name(wizard.root);
        wizard.name_pristine = true;
    }
    wizard.error.clear();
    // Choosing a folder only sets the root (and the default name/preview); it
    // never scans or adds sources. A different folder invalidates the relative
    // source paths collected for the old root, so they are cleared.
    if (wizard.root != previous_root) {
        wizard_clear_sources();
    }
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_next() {
    wizard.error.clear();
    if (wizard.page == 0) {
        if (wizard.root.empty()) {
            wizard.error = "folder: choose a project folder";
            recompute_layout();
            return;
        }
        if (wizard.targets.empty()) {
            wizard.error = "target: no target catalog is installed";
            recompute_layout();
            return;
        }
        const std::string target = wizard_selected_target();
        const CatalogEntry& entry = catalog_entry(target);
        if (target.empty()) {
            wizard.error = "target: no target catalog is installed";
            recompute_layout();
            return;
        }
        if (!entry.ok) {
            wizard.error =
                "target: " + (entry.error.empty()
                                  ? std::string("the target catalog is unavailable")
                                  : entry.error);
            recompute_layout();
            return;
        }
        wizard.page = 1;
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
    home_message.clear();
    home_message_error = false;
    home_dirty = true;
    recompute_layout();
}

void DebuggerSurface::Impl::wizard_create_project() {
    wizard.error.clear();
    const std::string target = wizard_selected_target();
    if (target.empty()) {
        wizard.error = "target: no target catalog is installed";
        return;
    }
    const CatalogEntry& entry = catalog_entry(target);
    if (!entry.ok) {
        wizard.error = "target: " + entry.error;
        return;
    }
    project::Project model = wizard_project_model();
    project::Diagnostics diagnostics =
        validate_editor_draft(model, wizard.root, &entry.catalog);
    if (wizard_selected_source_count() == 0) {
        diagnostics.add_error(
            project::DiagnosticCode::InvalidValue, "sources",
            "select at least one source file for the project");
    }
    if (diagnostics.has_errors()) {
        wizard.error = first_project_error_text(diagnostics);
        return;
    }
    const std::string root = wizard.root;
    const std::string name = project::resolve_name(model, root);
    project::ProjectLocation location;
    std::string error;
    if (!host->save_project_as(model, root, location, diagnostics, error)) {
        wizard.error = diagnostics.has_errors()
                           ? first_project_error_text(diagnostics)
                           : (error.empty() ? "cannot write the project file"
                                            : error);
        return;
    }
    // The document is written and exposed by the host; the wizard is done and
    // the editor opens on the Build card so the new project can be built at once.
    wizard = ProjectWizardState{};
    home_dirty = true;
    home_message = "created " + name;
    home_message_error = false;
    if (!project_editor_available()) {
        std::string open_error;
        if (!host->open_project(root, open_error) && !open_error.empty()) {
            home_message = "project created; " + open_error;
            home_message_error = true;
        }
    }
    if (project_editor_available()) {
        open_project_editor(4);
    } else {
        recompute_layout();
    }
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
        const bool has_targets = !wizard.targets.empty();
        const int field_count = has_targets ? 3 : 2;
        if (event.key == platform::key::Tab) {
            wizard.field = (wizard.field + 1) % field_count;
            // Repaint immediately: the focus outline moves and the frame's text
            // is cached, so a focus change without a relayout would look stale.
            recompute_layout();
            return true;
        }
        if (wizard.field == 2 && has_targets) {
            // Keyboard target selection: arrows move the single selected chip;
            // a locked host's select_target is a no-op (fixed/read-only).
            const int count = static_cast<int>(wizard.targets.size());
            if (event.key == platform::key::Up ||
                event.key == platform::key::Left) {
                wizard_select_target(std::max(0, wizard.target_cursor - 1));
                return true;
            }
            if (event.key == platform::key::Down ||
                event.key == platform::key::Right) {
                wizard_select_target(
                    std::min(count - 1, wizard.target_cursor + 1));
                return true;
            }
            if (event_character(event) == ' ') {
                wizard_select_target(wizard.target_cursor);
                return true;
            }
            return true;
        }
        if (event.key == platform::key::Up || event.key == platform::key::Down) {
            wizard.field = wizard.field == 0 ? 1 : 0;
            recompute_layout();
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
            // NAME/DESCRIPTION and the project-file preview are drawn from the
            // computed frame: relayout so keystrokes repaint at once.
            recompute_layout();
            return true;
        }
        const int character = event_character(event);
        if (character >= 32 && character < 127) {
            if (wizard.field == 0 && wizard.name_pristine) {
                text.clear();
                wizard.name_pristine = false;
            }
            text.push_back(static_cast<char>(character));
            recompute_layout();
        }
        return true;
    }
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
        wizard.source_cursor = std::min(count - 1, wizard.source_cursor + 1);
        keep_cursor_visible();
        return true;
    }
    if (event_character(event) == ' ' && count > 0) {
        wizard_toggle_source(wizard.source_cursor);
        recompute_layout();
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
    if (wizard.page > 0 && layout.wizard_back.contains(event.x, event.y)) {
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
            recompute_layout();
            return;
        }
        if (layout.wizard_description.contains(event.x, event.y)) {
            wizard.field = 1;
            recompute_layout();
            return;
        }
        for (int index = 0; index < layout.wizard_target_count; ++index) {
            if (layout.wizard_target_rows[static_cast<std::size_t>(index)]
                    .contains(event.x, event.y)) {
                wizard_select_target(index);
                return;
            }
        }
        return;
    }
    // Page 1: SOURCES + REVIEW.
    if (layout.wizard_add_files.contains(event.x, event.y)) {
        wizard_add_sources();
        return;
    }
    for (int index = 0; index < layout.wizard_source_count; ++index) {
        const int source_index = wizard.source_scroll + index;
        if (source_index >= static_cast<int>(wizard.sources.size())) {
            break;
        }
        if (layout.wizard_source_rows[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            wizard.source_cursor = source_index;
            wizard_toggle_source(source_index);
            recompute_layout();
            return;
        }
    }
}

void DebuggerSurface::Impl::draw_project_wizard(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect card = layout.wizard_panel;
    if (card.empty()) {
        return;
    }
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kBorder);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    canvas.fill(Rect{wizard_frame.left, wizard_frame.header_rule_y,
                     wizard_frame.inner, 1},
                ui::theme::kBorder);

    // Background boxes for editable fields, selector chips and the current
    // source row are drawn before the single text pass, so every string comes
    // from wizard_frame.lines at the exact position the tests can inspect.
    if (wizard.page == 0) {
        const auto field_box = [&](const Rect& rect, bool focused) {
            if (rect.empty()) {
                return;
            }
            canvas.fill(rect,
                        focused ? ui::theme::kPanelAlt : ui::theme::kPanel);
            canvas.frame(rect,
                         focused ? ui::theme::kAccent : ui::theme::kBorder);
        };
        field_box(layout.wizard_name, wizard.field == 0);
        field_box(layout.wizard_description, wizard.field == 1);
        const bool locked = host->target_locked();
        for (int index = 0; index < layout.wizard_target_count; ++index) {
            const Rect& chip =
                layout.wizard_target_rows[static_cast<std::size_t>(index)];
            if (chip.empty()) {
                continue;
            }
            const bool selected = index == wizard.target_cursor;
            canvas.fill(chip,
                        selected && !locked ? ui::theme::kPanelAlt
                                            : ui::theme::kPanel);
            canvas.frame(chip, selected && !locked ? ui::theme::kAccent
                                                   : ui::theme::kBorder);
        }
    } else {
        for (int index = 0; index < layout.wizard_source_count; ++index) {
            const int source_index = wizard.source_scroll + index;
            if (source_index == wizard.source_cursor) {
                canvas.frame(
                    layout.wizard_source_rows[static_cast<std::size_t>(index)],
                    ui::theme::kAccent);
            }
        }
    }

    for (const WizardLine& line : wizard_frame.lines) {
        canvas.text(line.x, line.y, line.text, line.color, line.role,
                    line.scale);
    }

    if (wizard.page == 0) {
        draw_chooser_button(canvas, layout.wizard_choose_folder,
                            "CHOOSE FOLDER", false);
    } else {
        draw_chooser_button(canvas, layout.wizard_add_files, "+ ADD FILES...",
                            false);
    }
    draw_chooser_button(canvas, layout.wizard_cancel, "CANCEL", false);
    draw_chooser_button(canvas, layout.wizard_next, wizard_primary_label(),
                        false);
    if (wizard.page == 1) {
        draw_chooser_button(canvas, layout.wizard_back, "BACK", false);
    }
}
// ---------------------------------------------------------------------------
// Project workflow editor (docs/project-workflow-implementation.md §7, task-220)
// ---------------------------------------------------------------------------

namespace {

bool read_file_text(const std::string& path, std::string& text) {
    std::ifstream input(host_path(path), std::ios::binary);
    if (!input) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(input),
                std::istreambuf_iterator<char>());
    return true;
}

std::string path_basename(std::string_view path) {
    if (path.empty()) {
        return {};
    }
    const std::filesystem::path file(host_path(path));
    const std::string name = file.filename().generic_string();
    return name.empty() ? std::string(path) : name;
}

std::string format_byte_count(std::uint64_t bytes) {
    char buffer[48] = {};
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buffer, sizeof(buffer), "%.2f MiB",
                      static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buffer, sizeof(buffer), "%.1f KiB",
                      static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llu B",
                      static_cast<unsigned long long>(bytes));
    }
    return buffer;
}

// A build artifact path as the editor shows it: project-relative when it lives
// under the project root (so screenshots/goldens never embed a checkout or temp
// directory), otherwise the absolute path the host reported.
std::string display_artifact_path(std::string_view root,
                                  std::string_view path) {
    if (path.empty()) {
        return {};
    }
    const std::string relative = relative_to_root(root, path);
    return relative.empty() ? std::string(path) : relative;
}

} // namespace

const DebuggerSurface::Impl::CatalogEntry&
DebuggerSurface::Impl::catalog_entry(const std::string& target) const {
    for (;;) {
        const std::uint64_t generation = host->catalog_generation();
        if (generation != catalogs_generation) {
            catalogs.clear();
            catalogs_generation = generation;
        }
        CatalogEntry& entry = catalogs[target];
        if (entry.probed) {
            return entry;
        }
        entry.probed = true;
        std::string error;
        entry.ok = host->target_catalog(target, entry.catalog, error);
        if (entry.ok && entry.catalog.target != target) {
            entry.ok = false;
            error = "catalog target \"" + entry.catalog.target +
                    "\" does not match \"" + target + "\"";
        }
        entry.error =
            entry.ok ? std::string()
                     : (error.empty()
                            ? "no target catalog is installed for " + target
                            : error);
        if (host->catalog_generation() != catalogs_generation) {
            // The probe reloaded a changed catalog layer; drop every cached
            // target and probe this one again at the now-current generation.
            continue;
        }
        return entry;
    }
}

std::vector<std::string> DebuggerSurface::Impl::available_targets() const {
    std::vector<std::string> ids;
    const bool locked = host->target_locked();
    const std::string locked_to = host->active_target();
    for (const std::string& id : project::target_ids()) {
        if (locked && !locked_to.empty() && id != locked_to) {
            continue;
        }
        if (catalog_entry(id).ok) {
            ids.push_back(id);
        }
    }
    return ids;
}

bool DebuggerSurface::Impl::project_editor_available() const {
    return host->open_project() != nullptr;
}

bool DebuggerSurface::Impl::project_editor_dirty() const {
    if (editor.multi) {
        return !(project_editor_multi_current() == editor.multi_saved);
    }
    return !(editor.draft == editor.saved);
}

project::MultiTargetProject DebuggerSurface::Impl::project_editor_multi_current()
    const {
    project::MultiTargetProject current = editor.multi_draft;
    current.name = editor.draft.name;
    current.description = editor.draft.description;
    current.build_root = editor.draft.build_root;
    current.sources = editor.draft.sources;
    current.external = editor.draft.external;
    current.build = editor.draft.build;
    current.targets[editor.draft.target] =
        project::target_profile_from_project(editor.draft);
    return current;
}

void DebuggerSurface::Impl::project_editor_sync_multi() {
    if (!editor.multi) {
        return;
    }
    editor.multi_draft = project_editor_multi_current();
}

std::string DebuggerSurface::Impl::editor_return_label() const {
    return program.loaded ? "RETURN TO DEBUGGER" : "BACK TO HOME";
}

void DebuggerSurface::Impl::open_project_editor(int section) {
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
    editor.draft = *open;
    editor.location = host->open_project_location();
    if (const project::MultiTargetProject* open_multi =
            host->open_multi_project();
        open_multi != nullptr) {
        editor.multi = true;
        editor.multi_draft = *open_multi;
        editor.multi_saved = *open_multi;
        project_editor_sync_multi();
        editor.multi_saved = editor.multi_draft;
    }
    editor.section = std::clamp(section, 0, 4);
    quit_after_editor_close = false;
    project_picker_open = false;
    legacy_prompt = LegacyPromptState{};

    const CatalogEntry& entry = catalog_entry(editor.draft.target);
    editor.has_catalog = entry.ok;
    editor.catalog = entry.ok ? entry.catalog : TargetCatalog{};
    editor.catalog_error = entry.error;
    if (entry.ok) {
        // A v2 document is loaded with defaults already applied by the host;
        // filling again is idempotent and keeps an older opened project's
        // controls from drawing nothing.
        project::apply_catalog_defaults(editor.draft, editor.catalog);
        if (!editor.catalog.default_optimization.empty() &&
            !editor.catalog.supports_optimization(editor.draft.optimization)) {
            editor.draft.optimization = editor.catalog.default_optimization;
        }
    }
    editor.saved = editor.draft;
    restore_project_editor_state();
    if (!editor.has_catalog) {
        editor.error = editor.catalog_error.empty()
                           ? "the target catalog for \"" + editor.draft.target +
                                 "\" is unavailable"
                           : editor.catalog_error;
    } else {
        (void)project_editor_validate();
    }
    project_editor_refresh_external();
    // The editor is the active modal, so a stale wizard cannot draw behind it.
    wizard = ProjectWizardState{};
    recompute_layout();
    project_editor_jump_to(editor.section);
}

void DebuggerSurface::Impl::project_editor_select_profile(
    const std::string& target) {
    if (!editor.multi || target.empty() || target == editor.draft.target) {
        return;
    }
    if (editor.multi_draft.targets.find(target) ==
        editor.multi_draft.targets.end()) {
        return;
    }
    if (editor.editing) {
        project_editor_commit_edit();
    }
    const bool was_dirty = project_editor_dirty();
    project_editor_sync_multi();
    const project::TargetResolutionResult resolved =
        project::resolve_target_project(editor.multi_draft, target);
    if (!resolved.ok) {
        editor.error = first_project_error_text(resolved.diagnostics);
        recompute_layout();
        return;
    }
    editor.draft = resolved.project;
    const CatalogEntry& entry = catalog_entry(target);
    editor.has_catalog = entry.ok;
    editor.catalog = entry.ok ? entry.catalog : TargetCatalog{};
    editor.catalog_error = entry.error;
    if (entry.ok) {
        project::apply_catalog_defaults(editor.draft, editor.catalog);
        if (!editor.catalog.default_optimization.empty() &&
            !editor.catalog.supports_optimization(editor.draft.optimization)) {
            editor.draft.optimization = editor.catalog.default_optimization;
        }
    }
    // The previous profile's build/map state is not this target's artifact.
    editor.build_results.clear();
    editor.last_good_images.clear();
    editor.build_error.clear();
    editor.build_status.clear();
    editor.build_log.clear();
    editor.build_log_scroll = 0;
    editor.build_log_open = false;
    editor.map = EditorMapState{};
    editor.save_as = SaveAsState{};
    editor.source_selected.clear();
    editor.source_cursor = -1;
    editor.external_cursor = -1;
    editor.object_cursor = -1;
    editor.error.clear();
    project_editor_sync_multi();
    if (!was_dirty) {
        editor.multi_saved = editor.multi_draft;
        editor.saved = editor.draft;
    }
    (void)project_editor_validate();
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
    retained_editor.target = editor.draft.target;
    retained_editor.build_results = editor.build_results;
    retained_editor.last_good_images = editor.last_good_images;
    retained_editor.build_error = editor.build_error;
    retained_editor.build_status = editor.build_status;
    retained_editor.build_log = editor.build_log;
    retained_editor.build_log_scroll = editor.build_log_scroll;
    retained_editor.map = editor.map;
}

void DebuggerSurface::Impl::restore_project_editor_state() {
    const bool matches = retained_editor.valid &&
                         retained_editor.root == editor.location.root &&
                         retained_editor.file == editor.location.file &&
                         retained_editor.target == editor.draft.target;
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
    editor.map = retained_editor.map;
    editor.map.full_open = false;
    editor.map.notice.clear();
    editor.map.tab = editor.map.kernel_present ? editor.map.tab : 0;
    // The wrapped log stays closed on reopen: the Build card retains the log
    // text and its LOG button.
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
    // same SAVE / DISCARD / CANCEL card the return control, CANCEL and Escape
    // exits use, and a clean draft closes the editor and lets the window close.
    // A pending read-only overlay is drawn above the editor, so drop it first
    // (nothing has run for a pending external build).
    editor.build_log_open = false;
    editor.map.full_open = false;
    editor.save_as.open = false;
    editor.external_prompt = ExternalPromptState{};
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

void DebuggerSurface::Impl::project_editor_jump_to(int section) {
    editor.section = std::clamp(section, 0, 4);
    if (!editor.open) {
        return;
    }
    recompute_layout();
    const int target = editor_anchor_offsets[static_cast<std::size_t>(
        editor.section)];
    const int viewport = layout.project_editor_content.height;
    const int max_scroll = std::max(0, editor.content_height - viewport);
    editor.scroll = std::clamp(target, 0, max_scroll);
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_scroll_to_map() {
    if (!editor.open || !editor.map.has_build) {
        return;
    }
    // The map lives in the Build card; keep BUILD as the active anchor.
    editor.section = 4;
    recompute_layout();
    const int viewport = layout.project_editor_content.height;
    const int max_scroll =
        std::max(0, editor.content_height - viewport);
    const int target =
        editor.map_offset >= 0 ? editor.map_offset : max_scroll;
    // Clamped: a map at the end of the content ends up at the bottom of the
    // viewport with its heading visible; the whole panel fits because
    // editor_map_panel_height() sizes it to the viewport.
    editor.scroll = std::clamp(target, 0, max_scroll);
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_focus_build() {
    if (!editor.open) {
        return;
    }
    // A failed build keeps the Build card's result visible: the status line,
    // action strip (with LOG) and inline log preview sit at the Build anchor's
    // top, while the retained/stale map below stays out of view until asked for.
    editor.section = 4;
    recompute_layout();
    const int viewport = layout.project_editor_content.height;
    const int max_scroll =
        std::max(0, editor.content_height - viewport);
    const int target =
        editor_anchor_offsets[static_cast<std::size_t>(editor.section)];
    editor.scroll = std::clamp(target, 0, max_scroll);
    recompute_layout();
}

std::string DebuggerSurface::Impl::editor_field_value(int field) const {
    switch (static_cast<EditorField>(field)) {
    case EditorField::Name: return editor.draft.name;
    case EditorField::Description: return editor.draft.description;
    case EditorField::BuildRoot: return editor.draft.build_root;
    case EditorField::Output: return editor.draft.output;
    case EditorField::Entry: return editor.draft.entry;
    case EditorField::Base: return editor.draft.base;
    case EditorField::Includes:
        return join_list_field(editor.draft.include_paths);
    case EditorField::Defines: return join_list_field(editor.draft.defines);
    }
    return {};
}

void DebuggerSurface::Impl::editor_set_field(int field, const std::string& value) {
    switch (static_cast<EditorField>(field)) {
    case EditorField::Name: editor.draft.name = value; break;
    case EditorField::Description: editor.draft.description = value; break;
    case EditorField::BuildRoot: editor.draft.build_root = value; break;
    case EditorField::Output: editor.draft.output = value; break;
    case EditorField::Entry: editor.draft.entry = value; break;
    case EditorField::Base: editor.draft.base = value; break;
    case EditorField::Includes:
        editor.draft.include_paths = split_list_field(value);
        break;
    case EditorField::Defines: editor.draft.defines = split_list_field(value); break;
    }
}

void DebuggerSurface::Impl::project_editor_begin_edit(int field) {
    editor.editing = true;
    editor.edit_field = field;
    editor.edit_buffer = editor_field_value(field);
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_commit_edit() {
    if (!editor.editing) {
        return;
    }
    const int field = editor.edit_field;
    const std::string value = editor.edit_buffer;
    editor.editing = false;
    editor.edit_field = -1;
    editor.edit_buffer.clear();
    editor_set_field(field, value);
    if (field == static_cast<int>(EditorField::Includes)) {
        for (const std::string& include : editor.draft.include_paths) {
            const std::string path =
                portable_path_from_root(editor.location.root, include);
            if (path_is_external_candidate(path)) {
                ensure_auto_external_entries(editor.draft, editor.location.root,
                                             {path});
            }
        }
    }
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_cancel_edit() {
    editor.editing = false;
    editor.edit_field = -1;
    editor.edit_buffer.clear();
    recompute_layout();
}

bool DebuggerSurface::Impl::project_editor_validate() {
    if (!editor.has_catalog) {
        editor.diagnostics = project::Diagnostics{};
        editor.error = editor.catalog_error.empty()
                           ? "the target catalog for \"" + editor.draft.target +
                                 "\" is unavailable"
                           : editor.catalog_error;
        return false;
    }
    editor.diagnostics = validate_editor_draft(editor.draft, editor.location.root,
                                               &editor.catalog);
    if (editor.diagnostics.has_errors()) {
        editor.error = first_project_error_text(editor.diagnostics);
        return false;
    }
    editor.error.clear();
    return true;
}

std::vector<std::string> DebuggerSurface::Impl::editor_source_rows() const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < editor.draft.sources.size(); ++index) {
        const std::string& path = editor.draft.sources[index];
        const bool selected =
            editor.source_selected.find(static_cast<int>(index)) !=
            editor.source_selected.end();
        std::string text = std::string(selected ? "[x] " : "[ ] ") +
                           path_basename(path) + "   " + path;
        if (!project_file_exists(editor.location.root, path)) {
            text += "   missing";
        }
        rows.push_back(std::move(text));
    }
    return rows;
}

std::vector<std::string>
DebuggerSurface::Impl::editor_external_source_rows() const {
    std::vector<std::string> rows;
    for (const project::ExternalEntry& entry : editor.draft.external) {
        rows.push_back(entry.path + "   " + entry.reason);
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::editor_library_rows() const {
    std::vector<std::string> rows;
    if (!editor.has_catalog) {
        return rows;
    }
    std::string last_group;
    for (const CatalogItemRow& entry :
         catalog_section_rows(editor.catalog, "libraries",
                              editor.draft.selections)) {
        if (entry.group_id != last_group) {
            last_group = entry.group_id;
            rows.push_back(upper_text(entry.group_label) + " - " +
                           (entry.one_of ? "CHOOSE ONE" : "MULTI-SELECT"));
        }
        std::string line = entry.one_of ? (entry.selected ? "(o) " : "( ) ")
                                       : (entry.selected ? "[x] " : "[ ] ");
        line += entry.label;
        if (entry.is_default) {
            line += "  [default]";
        }
        if (entry.has_fallback) {
            line += "  [fallback: " + entry.fallback + "]";
        }
        if (entry.far_calls) {
            line += "  [far calls]";
        }
        rows.push_back(std::move(line));
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::editor_boot_rows() const {
    std::vector<std::string> rows;
    if (!editor.has_catalog) {
        return rows;
    }
    std::string last_group;
    for (const CatalogItemRow& entry :
         catalog_section_rows(editor.catalog, "boot", editor.draft.selections)) {
        if (entry.group_id != last_group) {
            last_group = entry.group_id;
            rows.push_back(upper_text(entry.group_label) + " - CHOOSE ONE");
        }
        std::string line = entry.one_of ? (entry.selected ? "(o) " : "( ) ")
                                       : (entry.selected ? "[x] " : "[ ] ");
        line += entry.label;
        if (entry.is_default) {
            line += "  [default]";
        }
        if (entry.far_calls) {
            line += "  [far calls]";
        }
        rows.push_back(std::move(line));
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::Impl::editor_custom_object_rows() const {
    std::vector<std::string> rows;
    for (const std::string& path : editor.draft.custom_objects) {
        std::string line = path;
        if (!project_file_exists(editor.location.root, path)) {
            line += "   missing";
        }
        rows.push_back(std::move(line));
    }
    return rows;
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
            std::string row = status.target + ": built " + status.image;
            if (!status.kernel.empty()) {
                row += " + kernel " + status.kernel;
            }
            rows.push_back(std::move(row));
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

std::vector<std::string>
DebuggerSurface::Impl::editor_save_as_target_rows() const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < editor.save_as.targets.size(); ++index) {
        const std::string& id = editor.save_as.targets[index];
        const CatalogEntry& entry = catalog_entry(id);
        std::string label = entry.ok && !entry.catalog.display_name.empty()
                                ? entry.catalog.display_name
                                : id;
        rows.push_back(std::string(static_cast<int>(index) == editor.save_as.cursor
                                       ? "(o) "
                                       : "( ) ") +
                       id + "   " + label + "   " +
                       (editor.multi
                            ? std::string(".krproj")
                            : std::string(project::project_extension_for(id))));
    }
    return rows;
}

// --- Sources card actions ---------------------------------------------------

void DebuggerSurface::Impl::project_editor_toggle_source(int index) {
    if (index < 0 || index >= static_cast<int>(editor.draft.sources.size())) {
        return;
    }
    if (editor.source_selected.find(index) != editor.source_selected.end()) {
        editor.source_selected.erase(index);
    } else {
        editor.source_selected.insert(index);
    }
    editor.source_cursor = index;
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_add_sources() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::vector<std::string> files;
    std::string error;
    if (!host->choose_source_files_dialog(files, error, editor.location.root)) {
        if (!error.empty()) {
            editor.error = error;
            recompute_layout();
        }
        return;
    }
    project_editor_stage_sources(project_editor_plan_files(files), false);
}

void DebuggerSurface::Impl::project_editor_add_folder() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::string folder;
    std::string error;
    if (!host->choose_folder_dialog(folder, error, editor.location.root)) {
        if (!error.empty()) {
            editor.error = error;
            recompute_layout();
        }
        return;
    }
    std::vector<std::string> files;
    for (const std::string& unit : scan_project_sources(folder)) {
        files.push_back(project::resolve_relative_path(folder, unit));
    }
    project_editor_stage_sources(project_editor_plan_files(files), true);
}

DebuggerSurface::Impl::PendingSourceAdd
DebuggerSurface::Impl::project_editor_plan_files(
    const std::vector<std::string>& files) const {
    PendingSourceAdd plan;
    for (const std::string& file : files) {
        std::string relative =
            portable_path_from_root(editor.location.root, file);
        if (relative.empty()) {
            ++plan.unrepresentable;
            continue;
        }
        if (relative.empty()) {
            continue;
        }
        if (editor.has_catalog &&
            !editor.catalog.supports_source_extension(relative)) {
            ++plan.unsupported;
            continue;
        }
        const bool outside = path_is_external_candidate(relative);
        const bool covered =
            !outside ||
            external_entry_covers(editor.draft, editor.location.root, relative);
        const bool listed =
            std::find(editor.draft.sources.begin(), editor.draft.sources.end(),
                      relative) != editor.draft.sources.end();
        if (listed) {
            if (outside && !covered &&
                std::find(plan.external_paths.begin(), plan.external_paths.end(),
                          relative) == plan.external_paths.end()) {
                // The source is already listed but its explicit entry is
                // missing (a hand-edited or legacy document): stage the entry
                // so the reason prompt can repair it without duplicating the
                // source row.
                plan.external_paths.push_back(relative);
            } else {
                ++plan.duplicate;
            }
            continue;
        }
        plan.sources.push_back(relative);
        if (outside && !covered &&
            std::find(plan.external_paths.begin(), plan.external_paths.end(),
                      relative) == plan.external_paths.end()) {
            plan.external_paths.push_back(relative);
        }
    }
    return plan;
}

void DebuggerSurface::Impl::project_editor_stage_sources(PendingSourceAdd plan,
                                                         bool from_folder) {
    plan.from_folder = from_folder;
    if (plan.sources.empty() && plan.external_paths.empty()) {
        if (plan.unrepresentable > 0) {
            editor.error =
                from_folder
                    ? "the selected folder holds a file that cannot be referenced "
                      "relative to the project root"
                    : "the selected file cannot be referenced relative to the "
                      "project root";
        } else if (plan.unsupported > 0) {
            editor.error =
                from_folder
                    ? "the selected folder holds no source extensions this target "
                      "accepts"
                    : "the selected file has an extension this target does not "
                      "accept as a source";
        } else if (from_folder) {
            editor.error = "the selected folder holds no new supported sources";
        } else if (plan.duplicate > 0) {
            editor.error = "the selected source is already listed";
        }
        recompute_layout();
        return;
    }
    project_editor_apply_pending_sources(plan, std::string(kAutoExternalReason));
}

void DebuggerSurface::Impl::project_editor_apply_pending_sources(
    const PendingSourceAdd& plan, const std::string& reason) {
    std::vector<int> added_indices;
    int added_sources = 0;
    int added_entries = 0;
    for (const std::string& path : plan.sources) {
        if (std::find(editor.draft.sources.begin(), editor.draft.sources.end(),
                      path) != editor.draft.sources.end()) {
            continue;
        }
        editor.draft.sources.push_back(path);
        added_indices.push_back(
            static_cast<int>(editor.draft.sources.size()) - 1);
        ++added_sources;
    }
    for (const std::string& path : plan.external_paths) {
        bool known = false;
        for (const project::ExternalEntry& entry : editor.draft.external) {
            if (external_entry_matches_exact_path(entry, path)) {
                known = true;
                break;
            }
        }
        if (known) {
            continue;
        }
        editor.draft.external.push_back(project::ExternalEntry{path, reason});
        ++added_entries;
    }
    if (added_sources == 0 && added_entries == 0) {
        if (plan.unrepresentable > 0) {
            editor.error =
                plan.from_folder
                    ? "the selected folder holds a file that cannot be referenced "
                      "relative to the project root"
                    : "the selected file cannot be referenced relative to the "
                      "project root";
        } else if (plan.unsupported > 0) {
            editor.error =
                plan.from_folder
                    ? "the selected folder holds no source extensions this target "
                      "accepts"
                    : "the selected file has an extension this target does not "
                      "accept as a source";
        } else if (plan.from_folder) {
            editor.error = "the selected folder holds no new supported sources";
        } else {
            editor.error = "the selected source is already listed";
        }
        recompute_layout();
        return;
    }
    if (added_sources > 0) {
        editor.source_selected.clear();
        for (int index : added_indices) {
            editor.source_selected.insert(index);
        }
        editor.source_cursor = added_indices.back();
    }
    if (added_entries > 0) {
        editor.external_cursor =
            static_cast<int>(editor.draft.external.size()) - 1;
    }
    (void)project_editor_validate();
    std::string notice;
    if (plan.unsupported > 0) {
        notice = std::to_string(plan.unsupported) +
                 (plan.from_folder
                      ? " file(s) in the selected folder have an extension this "
                        "target does not accept as a source"
                      : " selected file(s) have an extension this target does "
                        "not accept as a source");
    }
    if (plan.unrepresentable > 0) {
        if (!notice.empty()) {
            notice += "; ";
        }
        notice += std::to_string(plan.unrepresentable) +
                  (plan.from_folder
                       ? " file(s) in the selected folder cannot be referenced "
                         "relative to the project root"
                       : " selected file(s) cannot be referenced relative to the "
                         "project root");
    }
    if (!notice.empty()) {
        editor.error = notice;
    }
    project_editor_jump_to(1);
}

void DebuggerSurface::Impl::project_editor_select_external(int index) {
    if (index < 0 ||
        index >= static_cast<int>(editor.draft.external.size())) {
        return;
    }
    editor.external_cursor = index;
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_begin_external_prompt(
    ExternalPromptState::Kind kind, int entry) {
    if (kind != ExternalPromptState::Kind::AddReason &&
        (entry < 0 ||
         entry >= static_cast<int>(editor.draft.external.size()))) {
        return;
    }
    editor.external_prompt = ExternalPromptState{};
    editor.external_prompt.open = true;
    editor.external_prompt.kind = kind;
    editor.external_prompt.entry = entry;
    if (kind == ExternalPromptState::Kind::EditPath) {
        editor.external_prompt.buffer =
            editor.draft.external[static_cast<std::size_t>(entry)].path;
    } else if (kind == ExternalPromptState::Kind::EditReason) {
        editor.external_prompt.buffer =
            editor.draft.external[static_cast<std::size_t>(entry)].reason;
    }
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_cancel_external_prompt() {
    editor.external_prompt = ExternalPromptState{};
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_confirm_external_prompt() {
    if (!editor.external_prompt.open) {
        return;
    }
    const std::string value = trim_text(editor.external_prompt.buffer);
    if (editor.external_prompt.kind ==
        ExternalPromptState::Kind::AddReason) {
        if (value.empty()) {
            editor.external_prompt.error =
                "a non-empty reason is required for external sources";
            recompute_layout();
            return;
        }
        const PendingSourceAdd plan = editor.external_prompt.pending;
        editor.external_prompt = ExternalPromptState{};
        project_editor_apply_pending_sources(plan, value);
        return;
    }
    const int entry = editor.external_prompt.entry;
    if (entry < 0 ||
        entry >= static_cast<int>(editor.draft.external.size())) {
        editor.external_prompt = ExternalPromptState{};
        recompute_layout();
        return;
    }
    if (editor.external_prompt.kind ==
        ExternalPromptState::Kind::EditPath) {
        const std::string path =
            project::is_absolute_path(value)
                ? value
                : project::normalize_relative_path(value);
        if (path.empty()) {
            editor.external_prompt.error =
                "an external path is required (not the project root)";
            recompute_layout();
            return;
        }
        editor.draft.external[static_cast<std::size_t>(entry)].path = path;
    } else {
        if (value.empty()) {
            editor.external_prompt.error =
                "a non-empty reason is required for external sources";
            recompute_layout();
            return;
        }
        editor.draft.external[static_cast<std::size_t>(entry)].reason = value;
    }
    editor.external_prompt = ExternalPromptState{};
    editor.external_cursor = entry;
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_remove_external() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    const int index = editor.external_cursor;
    if (index < 0 ||
        index >= static_cast<int>(editor.draft.external.size())) {
        return;
    }
    editor.draft.external.erase(editor.draft.external.begin() + index);
    if (editor.draft.external.empty()) {
        editor.external_cursor = -1;
    } else {
        editor.external_cursor = std::min(
            index, static_cast<int>(editor.draft.external.size()) - 1);
    }
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_remove_selected_sources() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::vector<int> indices(editor.source_selected.begin(),
                             editor.source_selected.end());
    if (indices.empty()) {
        if (editor.source_cursor >= 0 &&
            editor.source_cursor < static_cast<int>(editor.draft.sources.size())) {
            indices.push_back(editor.source_cursor);
        } else {
            editor.error = "sources: select one or more files to remove";
            recompute_layout();
            return;
        }
    }
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        if (*it >= 0 &&
            *it < static_cast<int>(editor.draft.sources.size())) {
            editor.draft.sources.erase(editor.draft.sources.begin() + *it);
        }
    }
    editor.source_selected.clear();
    editor.source_cursor = editor.draft.sources.empty()
                               ? -1
                               : std::min(indices.front(),
                                          static_cast<int>(
                                              editor.draft.sources.size()) -
                                              1);
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_move_source(int delta) {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::vector<int> indices(editor.source_selected.begin(),
                             editor.source_selected.end());
    if (indices.empty() && editor.source_cursor >= 0) {
        indices.push_back(editor.source_cursor);
    }
    if (indices.empty()) {
        return;
    }
    std::sort(indices.begin(), indices.end());
    const int count = static_cast<int>(editor.draft.sources.size());
    const int first = indices.front();
    const int last = indices.back();
    const int delta_step = delta < 0 ? -1 : 1;
    if (delta == 0 || first + delta_step < 0 || last + delta_step >= count) {
        return;
    }
    if (delta < 0) {
        // Rotate the selected block one row up.
        std::rotate(editor.draft.sources.begin() + first - 1,
                    editor.draft.sources.begin() + first,
                    editor.draft.sources.begin() + last + 1);
    } else {
        std::rotate(editor.draft.sources.begin() + first,
                    editor.draft.sources.begin() + last + 1,
                    editor.draft.sources.begin() + last + 2);
    }
    std::set<int> moved;
    for (int index : indices) {
        moved.insert(index + delta_step);
    }
    editor.source_selected = std::move(moved);
    editor.source_cursor += delta_step;
    recompute_layout();
}

// --- Runtime & Libraries / Boot catalog groups ------------------------------

void DebuggerSurface::Impl::project_editor_toggle_group_item(
    const std::string& group_id, const std::string& item_id) {
    if (!editor.has_catalog) {
        return;
    }
    const TargetCatalogGroup* group = editor.catalog.find_group(group_id);
    if (group == nullptr) {
        return;
    }
    if (group->selection == TargetCatalogSelection::One) {
        if (item_id.empty()) {
            if (!group->allow_none) {
                return;
            }
            editor.draft.selections.set(group_id, {});
        } else {
            if (group->find_item(item_id) == nullptr) {
                return;
            }
            editor.draft.selections.set_single(group_id, item_id);
        }
    } else {
        std::vector<std::string> current;
        if (editor.draft.selections.has_group(group_id)) {
            current = editor.draft.selections.for_group(group_id);
        } else {
            for (const TargetCatalogItem* item : group->default_items()) {
                current.push_back(item->id);
            }
        }
        const auto found =
            std::find(current.begin(), current.end(), item_id);
        if (found != current.end()) {
            current.erase(found);
        } else {
            if (group->find_item(item_id) == nullptr) {
                return;
            }
            current.push_back(item_id);
        }
        editor.draft.selections.set(group_id, current);
    }
    editor.error.clear();
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_select_none(const std::string& group_id) {
    if (!editor.has_catalog) {
        return;
    }
    const TargetCatalogGroup* group = editor.catalog.find_group(group_id);
    if (group == nullptr || group->selection != TargetCatalogSelection::One ||
        !group->allow_none) {
        return;
    }
    editor.draft.selections.set(group_id, {});
    (void)project_editor_validate();
    recompute_layout();
}

// --- Custom objects ---------------------------------------------------------

void DebuggerSurface::Impl::project_editor_add_object() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    std::string file;
    std::string error;
    if (!host->choose_source_file_dialog(file, error, editor.location.root)) {
        if (!error.empty()) {
            editor.error = error;
            recompute_layout();
        }
        return;
    }
    std::string relative = portable_path_from_root(editor.location.root, file);
    if (relative.empty()) {
        return;
    }
    if (std::find(editor.draft.custom_objects.begin(),
                  editor.draft.custom_objects.end(),
                  relative) != editor.draft.custom_objects.end()) {
        editor.error = "custom objects: \"" + relative + "\" is already listed";
        recompute_layout();
        return;
    }
    if (path_is_external_candidate(relative) &&
        !external_entry_covers(editor.draft, editor.location.root, relative)) {
        editor.draft.external.push_back(
            project::ExternalEntry{relative, std::string(kAutoExternalReason)});
        editor.external_cursor =
            static_cast<int>(editor.draft.external.size()) - 1;
    }
    editor.draft.custom_objects.push_back(relative);
    editor.object_cursor =
        static_cast<int>(editor.draft.custom_objects.size()) - 1;
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_remove_object() {
    if (editor.object_cursor < 0 ||
        editor.object_cursor >=
            static_cast<int>(editor.draft.custom_objects.size())) {
        editor.error = "custom objects: select an object to remove";
        recompute_layout();
        return;
    }
    editor.draft.custom_objects.erase(editor.draft.custom_objects.begin() +
                                      editor.object_cursor);
    editor.object_cursor =
        editor.draft.custom_objects.empty()
            ? -1
            : std::min(editor.object_cursor,
                       static_cast<int>(editor.draft.custom_objects.size()) - 1);
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_move_object(int delta) {
    const int count = static_cast<int>(editor.draft.custom_objects.size());
    const int index = editor.object_cursor;
    if (index < 0 || index >= count || delta == 0) {
        return;
    }
    const int destination = index + delta;
    if (destination < 0 || destination >= count) {
        return;
    }
    std::swap(editor.draft.custom_objects[static_cast<std::size_t>(index)],
              editor.draft.custom_objects[static_cast<std::size_t>(destination)]);
    editor.object_cursor = destination;
    recompute_layout();
}

// --- Save / Save As ---------------------------------------------------------

bool DebuggerSurface::Impl::project_editor_save() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        return false;
    }
    project::Diagnostics diagnostics;
    std::string error;
    bool saved = false;
    if (editor.multi) {
        project_editor_sync_multi();
        saved = host->save_multi_project(editor.multi_draft, editor.draft.target,
                                         editor.location, diagnostics, error);
    } else {
        saved = host->save_project(editor.draft, editor.location, diagnostics,
                                   error);
    }
    if (!saved) {
        if (diagnostics.has_errors()) {
            editor.diagnostics = std::move(diagnostics);
            editor.error = first_project_error_text(editor.diagnostics);
        } else {
            editor.error = error.empty() ? "cannot save the project" : error;
        }
        recompute_layout();
        return false;
    }
    if (editor.multi) {
        editor.multi_saved = editor.multi_draft;
    }
    editor.saved = editor.draft;
    editor.error.clear();
    editor.build_status =
        "saved " + path_basename(editor.location.file.empty()
                                     ? editor.location.root
                                     : editor.location.file);
    recompute_layout();
    return true;
}

void DebuggerSurface::Impl::project_editor_open_save_as() {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    editor.save_as = SaveAsState{};
    editor.save_as.targets = editor.multi
                                 ? project::target_profile_ids(editor.multi_draft)
                                 : available_targets();
    if (editor.save_as.targets.empty()) {
        editor.error = editor.multi
                           ? "save as: the project has no profile"
                           : "save as: no target catalog is installed";
        recompute_layout();
        return;
    }
    const auto found = std::find(editor.save_as.targets.begin(),
                                 editor.save_as.targets.end(),
                                 editor.draft.target);
    editor.save_as.cursor =
        found == editor.save_as.targets.end()
            ? 0
            : static_cast<int>(found - editor.save_as.targets.begin());
    editor.save_as.open = true;
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_confirm_save_as() {
    if (!editor.save_as.open) {
        return;
    }
    if (editor.multi) {
        const int cursor = std::clamp(
            editor.save_as.cursor, 0,
            static_cast<int>(editor.save_as.targets.size()) - 1);
        const std::string chosen =
            editor.save_as.targets[static_cast<std::size_t>(cursor)];
        if (!project::has_target_profile(editor.multi_draft, chosen)) {
            editor.error = "save as: unknown profile \"" + chosen + "\"";
            editor.save_as.open = false;
            recompute_layout();
            return;
        }
        project_editor_sync_multi();
        std::string root;
        std::string pick_error;
        if (!host->choose_folder_dialog(root, pick_error, editor.location.root)) {
            editor.save_as.open = false;
            if (!pick_error.empty()) {
                editor.error = pick_error;
            }
            recompute_layout();
            return;
        }
        if (root.empty()) {
            editor.save_as.open = false;
            editor.error = "save as: choose a project folder";
            recompute_layout();
            return;
        }
        project::ProjectLocation location;
        std::string error;
        project::Diagnostics diagnostics;
        if (!host->save_multi_project_as(editor.multi_draft, chosen, root,
                                         location, diagnostics, error)) {
            editor.save_as.open = false;
            if (diagnostics.has_errors()) {
                editor.diagnostics = std::move(diagnostics);
                editor.error = first_project_error_text(editor.diagnostics);
            } else {
                editor.error = error.empty() ? "cannot save the project" : error;
            }
            recompute_layout();
            return;
        }
        const bool root_changed = location.root != editor.location.root ||
                                  location.file != editor.location.file;
        editor.save_as.open = false;
        editor.location = location;
        editor.multi_saved = editor.multi_draft;
        editor.saved = editor.draft;
        if (root_changed) {
            editor.map = EditorMapState{};
            editor.build_results.clear();
            editor.last_good_images.clear();
            editor.build_log.clear();
            editor.build_log_scroll = 0;
            editor.build_log_open = false;
            editor.build_error.clear();
            editor.build_status.clear();
        }
        if (chosen != editor.draft.target) {
            project_editor_select_profile(chosen);
        }
        editor.error.clear();
        editor.build_status = "saved as " + path_basename(location.file);
        (void)project_editor_validate();
        recompute_layout();
        return;
    }
    if (editor.save_as.targets.empty()) {
        editor.error = "save as: no target catalog is installed";
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    const int cursor = std::clamp(editor.save_as.cursor, 0,
                                  static_cast<int>(editor.save_as.targets.size()) -
                                      1);
    const std::string chosen = editor.save_as.targets[static_cast<std::size_t>(cursor)];
    const CatalogEntry& target_entry = catalog_entry(chosen);
    if (!target_entry.ok) {
        editor.error = "save as: " + target_entry.error;
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    project::Project candidate = editor.draft;
    project::Diagnostics retarget_diagnostics;
    const bool target_changed = candidate.target != chosen;
    if (target_changed) {
        retarget_diagnostics = project::retarget_project(candidate, target_entry.catalog);
    }
    project::Diagnostics diagnostics =
        validate_editor_draft(candidate, editor.location.root,
                              &target_entry.catalog);
    for (const project::Diagnostic& item : retarget_diagnostics.items) {
        diagnostics.items.push_back(item);
    }
    if (diagnostics.has_errors()) {
        editor.diagnostics = std::move(diagnostics);
        editor.error = first_project_error_text(editor.diagnostics);
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    std::string root;
    std::string pick_error;
    if (!host->choose_folder_dialog(root, pick_error, editor.location.root)) {
        editor.save_as.open = false;
        if (!pick_error.empty()) {
            editor.error = pick_error;
        }
        recompute_layout();
        return;
    }
    if (root.empty()) {
        editor.save_as.open = false;
        editor.error = "save as: choose a project folder";
        recompute_layout();
        return;
    }
    project::Diagnostics root_diagnostics =
        validate_editor_draft(candidate, root, &target_entry.catalog);
    for (const project::Diagnostic& item : retarget_diagnostics.items) {
        root_diagnostics.items.push_back(item);
    }
    if (root_diagnostics.has_errors()) {
        editor.diagnostics = std::move(root_diagnostics);
        editor.error = first_project_error_text(editor.diagnostics);
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    project::ProjectLocation location;
    std::string error;
    if (!host->save_project_as(candidate, root, location, root_diagnostics,
                               error)) {
        editor.save_as.open = false;
        if (root_diagnostics.has_errors()) {
            editor.diagnostics = std::move(root_diagnostics);
            editor.error = first_project_error_text(editor.diagnostics);
        } else {
            editor.error = error.empty() ? "cannot save the project" : error;
        }
        recompute_layout();
        return;
    }
    const bool root_changed = location.root != editor.location.root ||
                              location.file != editor.location.file;
    editor.save_as.open = false;
    editor.draft = candidate;
    editor.saved = candidate;
    editor.location = location;
    editor.catalog = target_entry.catalog;
    editor.has_catalog = true;
    editor.catalog_error.clear();
    // A retarget replaces the machine (and its build artifacts); a new root
    // changes where the artifacts live. Neither may leave the previous target's
    // map labelled as current.
    if (target_changed || root_changed) {
        editor.map = EditorMapState{};
        editor.build_results.clear();
        editor.last_good_images.clear();
        editor.build_log.clear();
        editor.build_log_scroll = 0;
        editor.build_log_open = false;
        editor.build_error.clear();
        editor.build_status.clear();
    }
    std::string warning;
    for (const project::Diagnostic& item : retarget_diagnostics.items) {
        if (item.severity == project::DiagnosticSeverity::Warning) {
            warning = project::format_diagnostic(item);
            break;
        }
    }
    editor.error.clear();
    editor.build_status =
        "saved as " + path_basename(location.file) +
        (warning.empty() ? std::string() : "   (retarget: " + warning + ")");
    (void)project_editor_validate();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_confirm_save_as_multi() {
    if (!editor.save_as.open || editor.multi) {
        return;
    }
    project::MultiTargetProject multi =
        project::multi_target_from_project(editor.draft);
    std::map<std::string, TargetCatalog> owned;
    project::TargetCatalogMap catalog_map;
    project::Diagnostics retarget_diagnostics;
    for (const std::string& id : available_targets()) {
        const CatalogEntry& entry = catalog_entry(id);
        if (!entry.ok) {
            continue;
        }
        auto [it, inserted] = owned.emplace(id, entry.catalog);
        if (inserted) {
            catalog_map.emplace(id, &it->second);
        }
        if (id == editor.draft.target) {
            continue;
        }
        project::Project candidate = editor.draft;
        const project::Diagnostics retarget =
            project::retarget_project(candidate, entry.catalog);
        for (const project::Diagnostic& item : retarget.items) {
            retarget_diagnostics.items.push_back(item);
        }
        multi.targets[id] = project::target_profile_from_project(candidate);
    }
    project::Diagnostics defaults =
        project::apply_catalog_defaults(multi, catalog_map);
    if (defaults.has_errors()) {
        editor.diagnostics = std::move(defaults);
        editor.error = first_project_error_text(editor.diagnostics);
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    std::string root;
    std::string pick_error;
    if (!host->choose_folder_dialog(root, pick_error, editor.location.root)) {
        editor.save_as.open = false;
        if (!pick_error.empty()) {
            editor.error = pick_error;
        }
        recompute_layout();
        return;
    }
    if (root.empty()) {
        editor.save_as.open = false;
        editor.error = "save as: choose a project folder";
        recompute_layout();
        return;
    }
    project::Diagnostics validation =
        project::validate_multi_target_project(multi, catalog_map, root);
    for (const project::Diagnostic& item : retarget_diagnostics.items) {
        validation.items.push_back(item);
    }
    if (validation.has_errors()) {
        editor.diagnostics = std::move(validation);
        editor.error = first_project_error_text(editor.diagnostics);
        editor.save_as.open = false;
        recompute_layout();
        return;
    }
    project::ProjectLocation location;
    std::string error;
    project::Diagnostics save_diagnostics = validation;
    if (!host->save_multi_project_as(multi, editor.draft.target, root, location,
                                     save_diagnostics, error)) {
        editor.save_as.open = false;
        if (save_diagnostics.has_errors()) {
            editor.diagnostics = std::move(save_diagnostics);
            editor.error = first_project_error_text(editor.diagnostics);
        } else {
            editor.error = error.empty() ? "cannot save the project" : error;
        }
        recompute_layout();
        return;
    }
    const bool root_changed = location.root != editor.location.root ||
                              location.file != editor.location.file;
    editor.save_as.open = false;
    editor.multi = true;
    editor.multi_draft = multi;
    editor.multi_saved = multi;
    const project::TargetResolutionResult resolved =
        project::resolve_target_project(multi, editor.draft.target);
    if (resolved.ok) {
        editor.draft = resolved.project;
    }
    editor.saved = editor.draft;
    editor.location = location;
    if (root_changed) {
        editor.map = EditorMapState{};
        editor.build_results.clear();
        editor.last_good_images.clear();
        editor.build_log.clear();
        editor.build_log_scroll = 0;
        editor.build_log_open = false;
        editor.build_error.clear();
        editor.build_status.clear();
    }
    std::string warning;
    for (const project::Diagnostic& item : retarget_diagnostics.items) {
        if (item.severity == project::DiagnosticSeverity::Warning) {
            warning = project::format_diagnostic(item);
            break;
        }
    }
    editor.error.clear();
    editor.build_status =
        "saved as " + path_basename(location.file) + " (" +
        std::to_string(multi.targets.size()) + " profiles)" +
        (warning.empty() ? std::string() : "   (retarget: " + warning + ")");
    (void)project_editor_validate();
    recompute_layout();
}

// --- Build card actions and memory map --------------------------------------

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
        editor.external_error =
            error.empty() ? "cannot resolve the external build command" : error;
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
        // This session already trusted the command: run it without a second
        // prompt (the Build card still shows the argv it will run).
        project_editor_run_external_build();
        return;
    }
    editor.external_debug = false;
    editor.external_confirm = true;
    editor.external_focus = 0;
    editor.build_status = "external: waiting for confirmation";
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_run_build(bool clean, bool debug) {
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        editor.build_status = "not built: fix the field errors first";
        recompute_layout();
        return;
    }
    const std::string target = editor.draft.target;
    if (target.empty()) {
        editor.error = "target: the project names no target";
        editor.build_status = "nothing to build";
        recompute_layout();
        return;
    }
    // An external build command is arbitrary code from the document: it goes
    // through the trust card before it runs. CLEAN is the safe directory removal
    // and does not run the command.
    if (!clean && editor.draft.build.has_value()) {
        editor.external_debug = debug;
        project_editor_refresh_external();
        if (!editor.external_error.empty()) {
            editor.error = "external build: " + editor.external_error;
            editor.build_status = "external: the command could not be resolved";
            recompute_layout();
            return;
        }
        if (!editor.external.available || editor.external.argv.empty()) {
            editor.error = "the project's external build command could not be "
                           "resolved";
            editor.build_status = "external: the command could not be resolved";
            recompute_layout();
            return;
        }
        if (!editor.external.confirmed) {
            editor.external_confirm = true;
            editor.external_focus = 0;
            editor.build_status = "external: waiting for confirmation";
            recompute_layout();
            return;
        }
        project_editor_run_external_build();
        return;
    }

    editor.build_action = clean
                              ? ProjectEditorState::BuildAction::Clean
                              : (debug ? ProjectEditorState::BuildAction::BuildDebug
                                       : ProjectEditorState::BuildAction::Build);
    editor.build_running = true;
    editor.build_log.clear();
    editor.build_log_scroll = 0;
    editor.build_log_open = false;
    editor.build_status = clean ? "cleaning..."
                                : (debug ? "building and loading..." : "building...");
    recompute_layout();
    repaint_now();

    host->set_project_build_progress(
        [this](std::string_view progress) {
            project_editor_apply_progress(progress);
        });
    std::vector<ProjectBuildStatus> results;
    std::string error;
    const bool ok = host->build_project(editor.draft, editor.location, {target},
                                        clean, results, error);
    host->set_project_build_progress({});
    editor.build_running = false;
    editor.build_action = ProjectEditorState::BuildAction::None;
    project_editor_complete_build(results, error, clean, debug, ok, false);
}

void DebuggerSurface::Impl::project_editor_run_build_all() {
    if (!editor.multi) {
        return;
    }
    if (editor.editing) {
        project_editor_commit_edit();
    }
    if (!project_editor_validate()) {
        editor.build_status = "not built: fix the field errors first";
        recompute_layout();
        return;
    }
    if (editor.draft.build.has_value()) {
        // The external command is shared by every profile and writes one image:
        // it runs once for the active profile.
        project_editor_request_external_build();
        return;
    }
    project_editor_sync_multi();
    std::vector<std::string> targets =
        project::target_profile_ids(editor.multi_draft);
    if (targets.empty()) {
        editor.error = "the multi-target project has no profile";
        editor.build_status = "nothing to build";
        recompute_layout();
        return;
    }
    std::stable_partition(targets.begin(), targets.end(),
                          [this](const std::string& id) {
                              return id == editor.draft.target;
                          });
    editor.build_action = ProjectEditorState::BuildAction::Build;
    editor.build_running = true;
    editor.build_log.clear();
    editor.build_log_scroll = 0;
    editor.build_log_open = false;
    editor.build_status = "building all targets...";
    recompute_layout();
    repaint_now();
    host->set_project_build_progress([this](std::string_view progress) {
        project_editor_apply_progress(progress);
    });
    std::vector<ProjectBuildStatus> combined;
    std::string error;
    bool host_ok = true;
    for (const std::string& target : targets) {
        const CatalogEntry& entry = catalog_entry(target);
        const project::TargetResolutionResult resolved =
            project::resolve_target_project(editor.multi_draft, target);
        if (!resolved.ok || !entry.ok) {
            ProjectBuildStatus status;
            status.target = target;
            status.error =
                !entry.ok
                    ? (entry.error.empty()
                           ? "the target catalog for \"" + target +
                                 "\" is unavailable"
                           : entry.error)
                    : first_project_error_text(resolved.diagnostics);
            combined.push_back(std::move(status));
            continue;
        }
        project::Project view = resolved.project;
        project::apply_catalog_defaults(view, entry.catalog);
        std::vector<ProjectBuildStatus> results;
        std::string target_error;
        const bool ok = host->build_project(view, editor.location, {target},
                                            false, results, target_error);
        if (!ok) {
            host_ok = false;
        }
        if (error.empty() && !target_error.empty()) {
            error = target_error;
        }
        for (ProjectBuildStatus& status : results) {
            combined.push_back(std::move(status));
        }
    }
    host->set_project_build_progress({});
    editor.build_running = false;
    editor.build_action = ProjectEditorState::BuildAction::None;
    project_editor_complete_build(combined, error, false, false, host_ok,
                                  false);
}

void DebuggerSurface::Impl::project_editor_run_external_build() {
    editor.external_confirm = false;
    // Reaching this method means the confirmation (or an earlier session trust)
    // accepted the command; keep the displayed trust state in step.
    editor.external.confirmed = true;
    const std::string target = editor.draft.target;
    const bool debug = editor.external_debug;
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
    project_editor_complete_build(results, error, false, debug, ok, true);
}

void DebuggerSurface::Impl::project_editor_complete_build(
    const std::vector<ProjectBuildStatus>& results, const std::string& error,
    bool clean, bool debug, bool host_ok, bool external) {
    const std::string prefix = external ? "external: " : "";
    editor.build_results = results;
    editor.build_error = error;
    editor.last_good_images.clear();
    int succeeded = 0;
    const ProjectBuildStatus* good = nullptr;
    for (const ProjectBuildStatus& status : results) {
        if (status.ok) {
            ++succeeded;
            if (!status.clean && !status.image.empty()) {
                editor.last_good_images[status.target] = status.image;
                if (good == nullptr) {
                    good = &status;
                }
            }
        }
    }
    // The log is the document-wide error followed by every row's own error and
    // the complete compiler/linker/external output.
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
    editor.build_log_open = false;

    if (!host_ok || results.empty()) {
        editor.error = error.empty() ? (external
                                             ? "the external build produced no result"
                                             : "the project build produced no result")
                                     : error;
        editor.build_status = prefix + "build failed";
        if (editor.map.has_build) {
            editor.map.stale = true;
        }
        project_editor_focus_build();
        return;
    }
    if (clean) {
        editor.error = error;
        const int failed = static_cast<int>(results.size()) - succeeded;
        editor.build_status = prefix + "clean: " +
                              std::to_string(succeeded) + " ok, " +
                              std::to_string(failed) + " failed";
        if (editor.map.has_build) {
            editor.map.stale = true;
        }
        recompute_layout();
        return;
    }

    const int failed = static_cast<int>(results.size()) - succeeded;
    project_editor_apply_build_map(results, false);
    if (good == nullptr || failed > 0) {
        const std::string first_error =
            !error.empty() ? error
                           : (!results.empty() && !results.front().error.empty()
                                  ? results.front().error
                                  : std::string("build failed"));
        editor.error = error.empty() ? first_error : error;
        editor.build_status = prefix + "build failed: " + first_error;
        if (editor.map.has_build) {
            editor.map.stale = true;
        }
        project_editor_focus_build();
        return;
    }

    editor.error.clear();
    const std::string built_image = good->image;
    std::string status = prefix + "build succeeded: " + built_image;
    if (!good->kernel.empty()) {
        status += " + kernel " + good->kernel;
    }
    if (debug) {
        std::string load_error;
        if (host->load_project_build(*good, load_error)) {
            editor.map.loaded_generation = editor.map.generation;
            status += "; loaded " + built_image;
            if (!good->kernel.empty()) {
                status += " + kernel";
            }
            editor.error.clear();
        } else {
            status += "; load failed: " +
                      (load_error.empty() ? std::string("the built image could not be loaded")
                                          : load_error);
            editor.error = load_error.empty()
                               ? "the built image could not be loaded"
                               : load_error;
        }
    }
    editor.build_status = std::move(status);
    project_editor_scroll_to_map();
}

void DebuggerSurface::Impl::project_editor_apply_build_map(
    const std::vector<ProjectBuildStatus>& results, bool clean) {
    EditorMapState& map = editor.map;
    if (clean) {
        if (map.has_build) {
            map.stale = true;
        }
        return;
    }
    const ProjectBuildStatus* good = nullptr;
    for (const ProjectBuildStatus& status : results) {
        if (status.ok && !status.clean && !status.image.empty()) {
            good = &status;
            break;
        }
    }
    if (good == nullptr) {
        if (map.has_build) {
            map.stale = true;
        }
        return;
    }
    const auto load_map = [&](const std::string& path, ImageMap& model, bool& ok,
                              std::string& error_text) {
        ok = false;
        error_text.clear();
        if (path.empty()) {
            error_text = "map: no map path was reported";
            model = ImageMap{};
            return;
        }
        std::string text;
        if (!read_file_text(path, text)) {
            error_text = "map not found: " + path;
            model = ImageMap{};
            return;
        }
        ImageMapParseResult parsed = parse_image_map(text);
        model = std::move(parsed.map);
        ok = parsed.ok;
        if (!parsed.ok) {
            error_text = "map: " +
                         format_image_map_diagnostic(parsed.diagnostic);
        }
    };
    map.has_build = true;
    map.stale = false;
    map.generation += 1;
    map.notice.clear();
    map.image = editor_artifact_path(editor.location.root, good->image);
    map.program_map_path =
        good->map.empty() ? map_path_for_image(map.image)
                          : editor_artifact_path(editor.location.root, good->map);
    load_map(map.program_map_path, map.program, map.program_ok,
             map.program_error);
    if (!good->kernel.empty()) {
        map.kernel_present = true;
        map.kernel_image =
            editor_artifact_path(editor.location.root, good->kernel);
        map.kernel_map_path =
            good->kernel_map.empty()
                ? map_path_for_image(map.kernel_image)
                : editor_artifact_path(editor.location.root, good->kernel_map);
        load_map(map.kernel_map_path, map.kernel, map.kernel_ok,
                 map.kernel_error);
    } else {
        map.kernel_present = false;
        map.kernel_ok = false;
        map.kernel = ImageMap{};
        map.kernel_error.clear();
        map.kernel_image.clear();
        map.kernel_map_path.clear();
    }
    if (map.tab == 1 && !map.kernel_present) {
        map.tab = 0;
    }
}

bool DebuggerSurface::Impl::editor_map_live() const {
    const EditorMapState& map = editor.map;
    if (!program.loaded || map.generation == 0 ||
        map.loaded_generation != map.generation) {
        return false;
    }
    const std::string& selected_image =
        map.tab == 1 ? map.kernel_image : map.image;
    if (selected_image.empty()) {
        return false;
    }
    if (same_program_image(program.path, selected_image)) {
        return true;
    }
    // A kernel+user pair loads both images into one session; the loaded program
    // info may name either member of the pair.
    if (!map.image.empty() && same_program_image(program.path, map.image)) {
        return true;
    }
    if (!map.kernel_image.empty() &&
        same_program_image(program.path, map.kernel_image)) {
        return true;
    }
    return false;
}

std::vector<std::string> DebuggerSurface::Impl::editor_map_lines() const {
    std::vector<std::string> lines;
    const EditorMapState& map = editor.map;
    if (!map.has_build) {
        return lines;
    }
    const bool kernel_tab = map.tab == 1 && map.kernel_present;
    const ImageMap& model = kernel_tab ? map.kernel : map.program;
    const bool ok = kernel_tab ? map.kernel_ok : map.program_ok;
    const std::string& map_error = kernel_tab ? map.kernel_error : map.program_error;
    const std::string& map_path =
        kernel_tab ? map.kernel_map_path : map.program_map_path;
    const std::string& image = kernel_tab ? map.kernel_image : map.image;
    const std::string label = map.stale ? "last successful build (latest build is not current)"
                                        : "last successful build";
    lines.push_back("MEMORY MAP - " + label + " - " + editor.draft.target +
                    " - " + path_basename(image));
    if (map.kernel_present) {
        lines.push_back(std::string("tab: ") + (kernel_tab ? "KERNEL" : "PROGRAM"));
    }
    lines.push_back("map: " +
                    display_artifact_path(editor.location.root, map_path));
    lines.push_back("loaded: " +
                    std::string(editor_map_live() ? "yes" : "no"));
    if (map.kernel_present) {
        lines.push_back("kernel: " +
                        display_artifact_path(editor.location.root,
                                              map.kernel_image) +
                        "   kernel map: " +
                        display_artifact_path(editor.location.root,
                                              map.kernel_map_path));
    }
    if (!ok) {
        lines.push_back("map diagnostic: " + map_error);
        return lines;
    }
    unsigned bits = target_address_bits(editor.draft.target);
    if (bits == 0) {
        bits = 32;
    }
    const auto hex = [bits](std::uint64_t value) {
        return "0x" + hex_value(value, bits);
    };
    lines.push_back("base " + hex(model.base) + "   entry " +
                    hex(model.entry) + "   load span " +
                    hex(model.base) + "-" + hex(model.load_end) +
                    "   allocated " +
                    std::to_string(model.loaded_bytes) + " B   debug-only " +
                    std::to_string(model.debug_only_bytes) + " B");
    if (editor.has_catalog && !editor.catalog.memory_regions.empty()) {
        for (const TargetMemoryRegion& region : editor.catalog.memory_regions) {
            std::string line = "region " + region.label + "  " +
                               hex(region.start) + "-" +
                               hex(region.start + region.size) + "  " +
                               format_byte_count(region.size);
            const bool image_here =
                model.load_end > region.start && model.base < region.start + region.size;
            if (image_here) {
                line += "  [image]";
            }
            lines.push_back(std::move(line));
        }
    } else {
        lines.push_back("region (the target catalog declares no memory regions)");
    }
    if (editor_map_live()) {
        const std::vector<MemorySpan> spans = session->memory_usage();
        if (spans.empty()) {
            lines.push_back("live spans: (the loaded session reports no spans)");
        } else {
            for (const MemorySpan& span : spans) {
                std::string line = "live " + span.name + "  " +
                                   hex(span.base) + "-" +
                                   hex(span.base + span.reserved) +
                                   "  used " +
                                   (span.used_known
                                        ? format_byte_count(span.used)
                                        : std::string("?"));
                lines.push_back(std::move(line));
            }
        }
    } else {
        lines.push_back("live spans: not loaded - use Build & Debug for live "
                        "stack/heap");
    }
    lines.push_back("image detail " + hex(model.base) + "-" +
                    hex(model.load_end) + " - " +
                    std::to_string(model.loaded_bytes) + " B loaded");
    for (const ImageMapSection& section : model.sections) {
        std::string line = "section " + section.name + "  ";
        if (section.loaded) {
            line += hex(section.address) + "-" +
                    hex(section.address + section.size) + "  " +
                    std::to_string(section.size) + " B  loaded";
        } else {
            line += "-  " + std::to_string(section.size) + " B  debug-only";
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

void DebuggerSurface::Impl::project_editor_choose_map_tab(int tab) {
    if (tab == 1 && !editor.map.kernel_present) {
        return;
    }
    editor.map.tab = tab == 1 ? 1 : 0;
    editor.map.notice.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_open_full_map() {
    if (!editor.map.has_build) {
        return;
    }
    editor.map.full_open = true;
    editor.map.full_scroll = 0;
    editor.map.notice.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_close_full_map() {
    editor.map.full_open = false;
    editor.map.notice.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::project_editor_copy_map(bool full) {
    const EditorMapState& map = editor.map;
    const bool kernel_tab = map.tab == 1 && map.kernel_present;
    const ImageMap& model = kernel_tab ? map.kernel : map.program;
    (void)full;
    const std::string& text = model.raw;
    if (text.empty()) {
        editor.map.notice = "map: nothing to copy";
        recompute_layout();
        return;
    }
    if (!host->set_clipboard_text(text)) {
        editor.map.notice = "map: clipboard unavailable";
    } else {
        editor.map.notice = "map copied";
    }
    recompute_layout();
}

int DebuggerSurface::Impl::layout_project_editor_cards(int scroll, bool assign) {
    const Rect content = layout.project_editor_content;
    editor.map_offset = -1;
    const int content_top = content.y;
    const int left = content.x;
    const int inner = content.width;
    const int card_left = left + 18;
    const int card_inner = inner - 36;
    const int viewport_h = content.height;
    const auto fully_visible = [&](int y, int h) {
        return y >= scroll && y + h <= scroll + viewport_h;
    };
    const auto set = [&](Rect& target, int x, int y, int w, int h) {
        if (!assign) {
            return;
        }
        target = fully_visible(y, h)
                     ? Rect{x, content_top + y - scroll, w, h}
                     : Rect{};
    };
    if (assign) {
        layout.project_editor_name = Rect{};
        layout.project_editor_description = Rect{};
        layout.project_editor_build_root = Rect{};
        layout.project_editor_output = Rect{};
        layout.project_editor_build_output = Rect{};
        layout.project_editor_entry = Rect{};
        layout.project_editor_base = Rect{};
        layout.project_editor_includes = Rect{};
        layout.project_editor_defines = Rect{};
        layout.project_editor_optimization = Rect{};
        layout.project_editor_listings = Rect{};
        layout.project_editor_far_calls = Rect{};
        layout.project_editor_add_files = Rect{};
        layout.project_editor_add_folder = Rect{};
        layout.project_editor_remove = Rect{};
        layout.project_editor_move_up = Rect{};
        layout.project_editor_move_down = Rect{};
        layout.project_editor_edit_external_path = Rect{};
        layout.project_editor_edit_external_reason = Rect{};
        layout.project_editor_remove_external = Rect{};
        layout.project_editor_add_object = Rect{};
        layout.project_editor_move_object_up = Rect{};
        layout.project_editor_move_object_down = Rect{};
        layout.project_editor_remove_object = Rect{};
        layout.project_editor_build_debug = Rect{};
        layout.project_editor_build = Rect{};
        layout.project_editor_build_all = Rect{};
        layout.project_editor_clean = Rect{};
        layout.project_editor_external = Rect{};
        layout.project_editor_log_button = Rect{};
        layout.project_editor_map_panel = Rect{};
        layout.project_editor_map_program_tab = Rect{};
        layout.project_editor_map_kernel_tab = Rect{};
        layout.project_editor_open_map = Rect{};
        layout.project_editor_copy_map = Rect{};
        layout.project_editor_source_row_count = 0;
        layout.project_editor_source_first = 0;
        layout.project_editor_external_row_count = 0;
        layout.project_editor_external_row_first = 0;
        layout.project_editor_object_row_count = 0;
        layout.project_editor_object_first = 0;
        layout.project_editor_library_items.clear();
        layout.project_editor_boot_items.clear();
        for (Rect& row : layout.project_editor_profile_rows) {
            row = Rect{};
        }
        layout.project_editor_profile_count = 0;
    }
    const auto button = [&](Rect& target, int x, int y, std::string_view label,
                            int height = 26) {
        const int width =
            std::max(84, Canvas::text_width(label, FontRole::MonoSmall) + 20);
        set(target, x, y, width, height);
        return width;
    };

    const int gap = 14;
    int y = 0;

    // ---- Card 1: PROJECT ---------------------------------------------------
    editor_anchor_offsets[0] = y;
    const int project_top = y;
    set(layout.project_editor_name, card_left, project_top + 62, 236, 24);
    set(layout.project_editor_build_root, card_left + 640, project_top + 62,
        std::max(120, card_inner - 640), 24);
    set(layout.project_editor_description, card_left, project_top + 114, 620, 24);
    set(layout.project_editor_output, card_left + 660, project_top + 114,
        std::max(120, card_inner - 660), 24);
    if (editor.multi) {
        // Profile chips for a v3 document sit below the Project fields. Only a
        // multi-target session grows the card; a v2 layout is unchanged.
        const int chip_y = project_top + 152;
        int px = card_left;
        int written = 0;
        for (const std::string& id :
             project::target_profile_ids(editor.multi_draft)) {
            if (written >= static_cast<int>(
                              layout.project_editor_profile_rows.size())) {
                break;
            }
            const std::string label =
                (id == editor.draft.target ? "(o) " : "( ) ") + id;
            const int w =
                Canvas::text_width(label, FontRole::MonoSmall) + 20;
            if (assign && fully_visible(chip_y, 22)) {
                layout.project_editor_profile_rows[static_cast<std::size_t>(
                    written)] = Rect{px, content_top + chip_y - scroll, w, 22};
                layout.project_editor_profile_count = written + 1;
            }
            px += w + 8;
            ++written;
        }
    }
    y = project_top + (editor.multi ? 152 + 30 : 152) + gap;

    // ---- Card 2: SOURCES ---------------------------------------------------
    editor_anchor_offsets[1] = y;
    const int sources_top = y;
    {
        int bx = card_left;
        bx += button(layout.project_editor_add_files, bx, sources_top + 46,
                     "+ ADD FILES...") + 8;
        bx += button(layout.project_editor_add_folder, bx, sources_top + 46,
                     "ADD FOLDER...") + 8;
        bx += button(layout.project_editor_remove, bx, sources_top + 46,
                     "REMOVE SELECTED") + 8;
        bx += button(layout.project_editor_move_up, bx, sources_top + 46,
                     "MOVE UP") + 8;
        button(layout.project_editor_move_down, bx, sources_top + 46,
               "MOVE DOWN");
    }
    {
        const int row_start = sources_top + 84;
        const int row_step = 26;
        const int count = static_cast<int>(editor.draft.sources.size());
        int first = count;
        for (int index = 0; index < count; ++index) {
            const int row_y = row_start + index * row_step;
            if (fully_visible(row_y, 24)) {
                first = index;
                break;
            }
        }
        if (first < count) {
            const int max_rows =
                static_cast<int>(layout.project_editor_source_rows.size());
            int written = 0;
            for (int index = first;
                 index < count && written < max_rows; ++index) {
                const int row_y = row_start + index * row_step;
                if (!fully_visible(row_y, 24)) {
                    break;
                }
                if (assign) {
                    layout.project_editor_source_rows[static_cast<std::size_t>(
                        written)] =
                        Rect{card_left, content_top + row_y - scroll, card_inner,
                             24};
                }
                ++written;
            }
            if (assign) {
                layout.project_editor_source_first = first;
                layout.project_editor_source_row_count = written;
            }
        }
    }
    if (editor.draft.external.empty()) {
        y = sources_top + 84 +
            static_cast<int>(editor.draft.sources.size()) * 26 + 36;
    } else {
        const int external_count =
            static_cast<int>(editor.draft.external.size());
        const int external_top =
            sources_top + 84 +
            static_cast<int>(editor.draft.sources.size()) * 26 + 36;
        const int external_row_start = external_top + 24;
        int first = external_count;
        for (int index = 0; index < external_count; ++index) {
            const int row_y = external_row_start + index * 24;
            if (fully_visible(row_y, 22)) {
                first = index;
                break;
            }
        }
        if (first < external_count) {
            const int max_rows =
                static_cast<int>(layout.project_editor_external_rows.size());
            int written = 0;
            for (int index = first;
                 index < external_count && written < max_rows; ++index) {
                const int row_y = external_row_start + index * 24;
                if (!fully_visible(row_y, 22)) {
                    break;
                }
                if (assign) {
                    layout.project_editor_external_rows[static_cast<std::size_t>(
                        written)] =
                        Rect{card_left, content_top + row_y - scroll, card_inner,
                             22};
                }
                ++written;
            }
            if (assign) {
                layout.project_editor_external_row_first = first;
                layout.project_editor_external_row_count = written;
            }
        }
        const int external_buttons_y =
            external_row_start + external_count * 24 + 8;
        int bx = card_left;
        bx += button(layout.project_editor_edit_external_path, bx,
                     external_buttons_y, "EDIT PATH") + 8;
        bx += button(layout.project_editor_edit_external_reason, bx,
                     external_buttons_y, "EDIT REASON") + 8;
        button(layout.project_editor_remove_external, bx, external_buttons_y,
               "REMOVE ENTRY");
        y = external_buttons_y + 26 + 14;
    }

    // ---- Card 3: RUNTIME & LIBRARIES --------------------------------------
    editor_anchor_offsets[2] = y;
    {
        const int libraries_top = y;
        const auto entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "libraries",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        layout.project_editor_library_items.assign(entries.size(), Rect{});
        int cy = libraries_top + 46;
        std::string last_group;
        const int description_width = std::max(40, card_inner + 12 - 64);
        const int description_line_height =
            std::max(1, Canvas::text_height(FontRole::MonoSmall));
        for (std::size_t index = 0; index < entries.size(); ++index) {
            const CatalogItemRow& entry = entries[index];
            if (entry.group_id != last_group) {
                last_group = entry.group_id;
                cy += 26;
            }
            const std::vector<std::string> description_lines =
                wrap_log_lines(entry.description, description_width,
                               FontRole::MonoSmall);
            const int row_height =
                27 + std::max(1, static_cast<int>(description_lines.size())) *
                         description_line_height +
                4;
            set(layout.project_editor_library_items[index], card_left - 6, cy,
                card_inner + 12, row_height);
            cy += row_height + 6;
        }
        if (entries.empty()) {
            cy += 24;
        }
        // Custom objects block.
        cy += 26;
        {
            const int object_start = cy;
            const int count =
                static_cast<int>(editor.draft.custom_objects.size());
            int first = count;
            for (int index = 0; index < count; ++index) {
                const int row_y = object_start + index * 24;
                if (fully_visible(row_y, 22)) {
                    first = index;
                    break;
                }
            }
            if (first < count) {
                const int max_rows =
                    static_cast<int>(layout.project_editor_object_rows.size());
                int written = 0;
                for (int index = first;
                     index < count && written < max_rows; ++index) {
                    const int row_y = object_start + index * 24;
                    if (!fully_visible(row_y, 22)) {
                        break;
                    }
                    if (assign) {
                        layout.project_editor_object_rows[static_cast<std::size_t>(
                            written)] =
                            Rect{card_left, content_top + row_y - scroll,
                                 card_inner, 22};
                    }
                    ++written;
                }
                if (assign) {
                    layout.project_editor_object_first = first;
                    layout.project_editor_object_row_count = written;
                }
            }
            cy = object_start + count * 24 + 10;
            int bx = card_left;
            bx += button(layout.project_editor_add_object, bx, cy,
                         "+ ADD OBJECT...") + 8;
            bx += button(layout.project_editor_move_object_up, bx, cy,
                         "MOVE UP") + 8;
            bx += button(layout.project_editor_move_object_down, bx, cy,
                         "MOVE DOWN") + 8;
            button(layout.project_editor_remove_object, bx, cy, "REMOVE");
            cy += 26 + 24;
        }
        y = cy + 10;
    }

    // ---- Card 4: BOOT (absent when the catalog declares no boot groups) ----
    editor_anchor_offsets[3] = y;
    {
        const int boot_top = y;
        const auto entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "boot",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        layout.project_editor_boot_items.assign(entries.size(), Rect{});
        if (!entries.empty()) {
            int cy = boot_top + 46;
            std::string last_group;
            for (std::size_t index = 0; index < entries.size(); ++index) {
                const CatalogItemRow& entry = entries[index];
                if (entry.group_id != last_group) {
                    last_group = entry.group_id;
                    cy += 26;
                }
                set(layout.project_editor_boot_items[index], card_left - 6, cy,
                    card_inner + 12, 46);
                cy += 52;
            }
            y = cy + 28;
        }
    }

    // ---- Card 5: BUILD -----------------------------------------------------
    editor_anchor_offsets[4] = y;
    {
        const int build_top = y;
        int cy = build_top + 46;
        // Row 1: optimization + listings.
        set(layout.project_editor_optimization, card_left + 130, cy, 150, 24);
        set(layout.project_editor_listings, card_left + 640, cy, 70, 24);
        cy += 36;
        // Row 2: output + far calls.
        set(layout.project_editor_build_output, card_left + 130, cy, 360, 24);
        set(layout.project_editor_far_calls, card_left + 640, cy, 70, 24);
        cy += 36;
        // Row 3: entry + base.
        set(layout.project_editor_entry, card_left + 130, cy, 200, 24);
        set(layout.project_editor_base, card_left + 390, cy, 200, 24);
        cy += 36;
        // Row 4: includes.
        set(layout.project_editor_includes, card_left + 130, cy, card_inner - 130,
            24);
        cy += 36;
        // Row 5: defines.
        set(layout.project_editor_defines, card_left + 130, cy, card_inner - 130,
            24);
        cy += 36;
        // Status line, then action buttons.
        cy += 28;
        int bx = card_left;
        bx += button(layout.project_editor_build_debug, bx, cy,
                     "BUILD & DEBUG") + 8;
        bx += button(layout.project_editor_build, bx, cy, "BUILD") + 8;
        if (editor.multi) {
            bx += button(layout.project_editor_build_all, bx, cy,
                         "BUILD ALL") + 8;
        }
        bx += button(layout.project_editor_clean, bx, cy, "CLEAN") + 8;
        if (editor.draft.build.has_value()) {
            bx += button(layout.project_editor_external, bx, cy,
                         "EXTERNAL BUILD") + 8;
        }
        if (!editor.build_log.empty()) {
            button(layout.project_editor_log_button, bx, cy, "LOG");
        }
        cy += 26 + 22;
        // Inline log preview (the complete text is one click away via LOG).
        if (!editor.build_log.empty()) {
            const std::vector<std::string> lines =
                wrap_log_lines(editor.build_log, card_inner - 20,
                               FontRole::MonoSmall);
            const int shown = std::min<int>(static_cast<int>(lines.size()), 8);
            const int box_height = shown * 16 + 14;
            cy += box_height + 12;
        }
        // MEMORY MAP panel.
        if (editor.map.has_build) {
            const int map_height = editor_map_panel_height();
            const int map_top = cy;
            editor.map_offset = map_top;
            set(layout.project_editor_map_panel, card_left, map_top, card_inner,
                map_height);
            if (fully_visible(map_top, map_height)) {
                const int map_screen_y = content_top + map_top - scroll;
                const int map_x = card_left + 18;
                if (editor.map.kernel_present) {
                    set(layout.project_editor_map_program_tab, map_x,
                        map_top + 40, 84, 24);
                    set(layout.project_editor_map_kernel_tab, map_x + 90,
                        map_top + 40, 84, 24);
                }
                const int buttons_y = map_top + map_height - 38;
                set(layout.project_editor_open_map, map_x, buttons_y, 124, 24);
                set(layout.project_editor_copy_map, map_x + 132, buttons_y, 100,
                    24);
                (void)map_screen_y;
            }
            cy += map_height + 12;
        }
        y = cy + 18;
    }

    if (assign) {
        layout.project_editor_content_height = y;
    }
    return y;
}

int DebuggerSurface::Impl::editor_map_panel_height() {
    const EditorMapState& map = editor.map;
    if (!map.has_build) {
        return 0;
    }
    const bool kernel_tab = map.tab == 1 && map.kernel_present;
    const bool ok = kernel_tab ? map.kernel_ok : map.program_ok;
    const ImageMap& model = kernel_tab ? map.kernel : map.program;
    int h = 12;
    h += 28;  // heading row
    if (map.kernel_present) {
        h += 34;  // Program/Kernel tabs
    }
    h += 20;  // summary line 1
    h += 24;  // summary line 2 (map path + loaded)
    if (!ok) {
        h += 24;  // diagnostic
    } else {
        h += 22;  // regions heading
        int regions = editor.has_catalog
                          ? static_cast<int>(editor.catalog.memory_regions.size())
                          : 0;
        regions = std::min(regions, 8);
        h += (regions > 0 ? regions : 1) * 22;
        h += 22;  // live heading
        h += 24;  // live line
        h += 24;  // image detail heading
        h += 32;  // strip
        h += 22;  // legend
        h += 22;  // sections heading
        const int sections_total = static_cast<int>(model.sections.size());
        // Fit the inline SECTIONS rows into the editor viewport so the map panel
        // is never taller than the area showing it: auto-scroll and the BUILD
        // anchor can then reveal the real panel (the full-map modal keeps every
        // section). The cap of 14 rows is unchanged.
        const int viewport = layout.project_editor_content.height > 0
                                 ? layout.project_editor_content.height
                                 : 664;
        const int tail = 22 + 10 + 26 + 12;  // totals + gap + buttons + pad
        const int room_rows = std::max(0, (viewport - h - tail) / 20);
        int rows = std::min(sections_total, 14);
        if (sections_total > rows) {
            rows = std::min(rows, std::max(0, room_rows - 1));
        } else {
            rows = std::min(rows, room_rows);
        }
        rows = std::max(0, rows);
        editor.map.section_rows = rows;
        h += rows * 20;
        if (sections_total > rows) {
            h += 20;
        }
        h += 22;  // totals
    }
    h += 10;  // gap above buttons
    h += 26;  // buttons
    h += 12;  // bottom pad
    return h;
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
    home_message.clear();
    home_message_error = false;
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

// --- External project build trust and execution -----------------------------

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

void DebuggerSurface::Impl::repaint_now() {
    if (repaint_callback) {
        repaint_callback();
    }
}

// --- Painting ---------------------------------------------------------------

void DebuggerSurface::Impl::draw_project_editor_map(Canvas& canvas) {
    if (layout.project_editor_map_panel.empty()) {
        return;
    }
    const Rect panel = layout.project_editor_map_panel;
    canvas.fill(panel, ui::theme::kBackground);
    canvas.frame(panel, ui::theme::kBorder);
    const EditorMapState& map = editor.map;
    const bool kernel_tab = map.tab == 1 && map.kernel_present;
    const ImageMap& model = kernel_tab ? map.kernel : map.program;
    const bool ok = kernel_tab ? map.kernel_ok : map.program_ok;
    const std::string& map_error = kernel_tab ? map.kernel_error : map.program_error;
    const std::string& map_path =
        kernel_tab ? map.kernel_map_path : map.program_map_path;
    const std::string& image = kernel_tab ? map.kernel_image : map.image;
    const unsigned bits = [&]() {
        unsigned value = target_address_bits(editor.draft.target);
        return value == 0 ? 32U : value;
    }();
    const auto hex = [bits](std::uint64_t value) {
        return "0x" + hex_value(value, bits);
    };
    const int x0 = panel.x + 18;
    const int w = panel.width - 36;
    int y = panel.y + 12;

    canvas.text(x0, y, "MEMORY MAP", ui::theme::kText, FontRole::UiBold);
    const std::string right =
        std::string(map.stale ? "last successful build - latest build is not current"
                              : "last successful build") +
        " - " + editor.draft.target + " - " + path_basename(image);
    const int right_width = Canvas::text_width(right, FontRole::MonoSmall);
    canvas.text(x0 + std::max(0, w - right_width), y + 3,
                clip(right, std::max(0, w - 150), FontRole::MonoSmall),
                map.stale ? ui::theme::kBad : ui::theme::kStats,
                FontRole::MonoSmall);
    y += 28;

    if (map.kernel_present) {
        const auto tab = [&](const Rect& rect, std::string_view label, bool active) {
            if (rect.empty()) {
                return;
            }
            canvas.fill(rect, active ? ui::theme::kPanelAlt : ui::theme::kPanel);
            canvas.frame(rect, active ? ui::theme::kAccent : ui::theme::kBorder);
            canvas.text(rect.x + 10, rect.y + 5, label,
                        active ? ui::theme::kText : ui::theme::kDim,
                        FontRole::MonoSmall);
        };
        tab(layout.project_editor_map_program_tab, "PROGRAM", map.tab == 0);
        tab(layout.project_editor_map_kernel_tab, "KERNEL", map.tab == 1);
        y += 34;
    }

    if (ok) {
        canvas.text(x0, y,
                    clip("base " + hex(model.base) + "   entry " +
                             hex(model.entry) + "   load span " + hex(model.base) +
                             "-" + hex(model.load_end) + "   allocated " +
                             format_byte_count(model.loaded_bytes) +
                             "   debug-only " +
                             format_byte_count(model.debug_only_bytes),
                         w, FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
    }
    y += 20;
    const bool live = editor_map_live();
    canvas.text(x0, y,
                clip("map: " +
                         display_artifact_path(editor.location.root, map_path) +
                         "   " +
                         (live ? "LIVE - loaded program is this image"
                               : "not loaded - use Build & Debug for live stack/heap"),
                     w, FontRole::MonoSmall),
                live ? ui::theme::kGood : ui::theme::kDim, FontRole::MonoSmall);
    y += 24;

    if (!ok) {
        canvas.text(x0, y,
                    clip((map_error.empty() ? "map diagnostic: the map is unavailable"
                                            : map_error),
                         w, FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
        y += 24;
    } else {
        canvas.text(x0, y,
                    "ADDRESS REGIONS - FROM " + editor.draft.target +
                        " CATALOG",
                    ui::theme::kDim, FontRole::MonoSmall);
        y += 22;
        std::vector<MemorySpan> spans;
        if (live) {
            spans = session->memory_usage();
        }
        if (!editor.has_catalog || editor.catalog.memory_regions.empty()) {
            canvas.text(x0, y,
                        "(the target catalog declares no memory regions; "
                        "showing the binary-only map)",
                        ui::theme::kDim, FontRole::MonoSmall);
            y += 22;
        } else {
            int shown = 0;
            for (const TargetMemoryRegion& region : editor.catalog.memory_regions) {
                if (shown >= 8) {
                    break;
                }
                ++shown;
                const std::uint64_t region_end = region.start + region.size;
                const bool image_here = model.load_end > region.start &&
                                        model.base < region_end;
                bool live_here = false;
                for (const MemorySpan& span : spans) {
                    if (span.base + span.reserved > region.start &&
                        span.base < region_end) {
                        live_here = true;
                        break;
                    }
                }
                std::string marker;
                if (image_here) {
                    marker += " [image]";
                }
                if (live_here) {
                    marker += " [live]";
                }
                canvas.text(x0, y,
                            clip(region.label + "  " + hex(region.start) + "-" +
                                     hex(region_end) + "  " +
                                     format_byte_count(region.size) + marker,
                                 w, FontRole::MonoSmall),
                            (image_here || live_here) ? ui::theme::kText
                                                      : ui::theme::kStats,
                            FontRole::MonoSmall);
                y += 22;
            }
        }
        canvas.text(x0, y, "LIVE SPANS - AFTER BUILD & DEBUG", ui::theme::kDim,
                    FontRole::MonoSmall);
        y += 22;
        if (live) {
            if (spans.empty()) {
                canvas.text(x0, y,
                            "(the loaded session reports no memory spans)",
                            ui::theme::kDim, FontRole::MonoSmall);
            } else {
                std::string line;
                for (std::size_t index = 0; index < spans.size(); ++index) {
                    if (index != 0) {
                        line += "  -  ";
                    }
                    const MemorySpan& span = spans[index];
                    line += span.name + " " + hex(span.base) + "-" +
                            hex(span.base + span.reserved) + " used " +
                            (span.used_known ? format_byte_count(span.used)
                                             : std::string("?"));
                }
                canvas.text(x0, y, clip(line, w, FontRole::MonoSmall),
                            ui::theme::kStats, FontRole::MonoSmall);
            }
        } else {
            canvas.text(x0, y,
                        "not loaded - use Build & Debug for live stack/heap; "
                        "no spans from a different image are shown",
                        ui::theme::kDim, FontRole::MonoSmall);
        }
        y += 24;

        canvas.text(x0, y,
                    "IMAGE DETAIL - " + hex(model.base) + "-" +
                        hex(model.load_end) + " - " +
                        format_byte_count(model.loaded_bytes) + " LOADED",
                    ui::theme::kDim, FontRole::MonoSmall);
        y += 24;
        const Rect strip{x0, y, w, 24};
        canvas.fill(strip, ui::theme::kPanel);
        canvas.frame(strip, ui::theme::kBorder);
        const std::uint64_t span_bytes =
            std::max<std::uint64_t>(1, model.load_end - model.base);
        std::vector<std::string> legend_names;
        for (const ImageMapSection& section : model.sections) {
            if (!section.loaded) {
                continue;
            }
            legend_names.push_back(section.name);
            const int sx = static_cast<int>(
                static_cast<std::uint64_t>(w) *
                (section.address - model.base) / span_bytes);
            const int sw = std::max(
                2, static_cast<int>(static_cast<std::uint64_t>(w) *
                                    section.size / span_bytes));
            const int segment_left = std::min(x0 + w - 2, x0 + sx);
            const int segment_right = std::min(x0 + w, segment_left + sw);
            const int colour_index =
                static_cast<int>(legend_names.size()) % 4;
            static const Color kPalette[4] = {
                ui::theme::kAccent, ui::theme::kGood, ui::theme::kStats,
                Color{180, 132, 86, 255}};
            canvas.fill(
                Rect{segment_left, y + 1,
                     std::max(1, segment_right - segment_left), 22},
                kPalette[colour_index]);
            if (segment_right - segment_left > 56) {
                canvas.text(segment_left + 6, y + 5,
                            clip(section.name, segment_right - segment_left - 10,
                                 FontRole::MonoSmall),
                            ui::theme::kBackground, FontRole::MonoSmall);
            }
        }
        y += 32;
        int legend_x = x0;
        static const Color kLegend[4] = {ui::theme::kAccent, ui::theme::kGood,
                                         ui::theme::kStats,
                                         Color{180, 132, 86, 255}};
        for (std::size_t index = 0;
             index < legend_names.size() && index < 5; ++index) {
            const std::string label = legend_names[index];
            if (legend_x + Canvas::text_width(label, FontRole::MonoSmall) + 28 >
                x0 + w - 250) {
                break;
            }
            canvas.fill(Rect{legend_x, y + 4, 9, 9}, kLegend[index % 4]);
            canvas.text(legend_x + 14, y, label, ui::theme::kStats,
                        FontRole::MonoSmall);
            legend_x += Canvas::text_width(label, FontRole::MonoSmall) + 28;
        }
        const std::string no_debug =
            "debug-only sections are not loaded";
        canvas.text(x0 + std::max(0, w -
                                    Canvas::text_width(no_debug,
                                                       FontRole::MonoSmall)),
                    y, no_debug, ui::theme::kDim, FontRole::MonoSmall);
        y += 22;

        canvas.text(x0, y, "SECTIONS", ui::theme::kDim, FontRole::MonoSmall);
        y += 22;
        const int sections_total = static_cast<int>(model.sections.size());
        const int shown_sections =
            std::min(sections_total, editor.map.section_rows);
        for (int index = 0; index < shown_sections; ++index) {
            const ImageMapSection& section =
                model.sections[static_cast<std::size_t>(index)];
            std::string start = "-";
            std::string end = "-";
            if (section.loaded) {
                start = hex(section.address);
                end = hex(section.address + section.size);
            }
            canvas.text(x0, y, clip(section.name, 210, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
            canvas.text(x0 + 220, y, start, ui::theme::kStats,
                        FontRole::MonoSmall);
            canvas.text(x0 + 350, y, end, ui::theme::kStats,
                        FontRole::MonoSmall);
            const std::string size_text = std::to_string(section.size);
            canvas.text(x0 + w - 120 - Canvas::text_width(size_text, FontRole::MonoSmall),
                        y, size_text, ui::theme::kText, FontRole::MonoSmall);
            canvas.text(x0 + w - 100, y,
                        section.loaded ? "loaded" : "debug-only",
                        section.loaded ? ui::theme::kGood : ui::theme::kDim,
                        FontRole::MonoSmall);
            y += 20;
        }
        if (sections_total > shown_sections) {
            canvas.text(x0, y,
                        "... +" + std::to_string(sections_total - shown_sections) +
                            " more sections (OPEN FULL MAP)",
                        ui::theme::kDim, FontRole::MonoSmall);
            y += 20;
        }
        canvas.text(x0, y,
                    clip(std::to_string(sections_total) + " sections - loaded " +
                             format_byte_count(model.loaded_bytes) +
                             " - debug-only " +
                             format_byte_count(model.debug_only_bytes) +
                             " - load extent " + hex(model.base) + "-" +
                             hex(model.load_end),
                         w, FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
        y += 22;
    }

    // Footer buttons and the copy/diagnostic notice.
    const Rect open_rect = layout.project_editor_open_map;
    const Rect copy_rect = layout.project_editor_copy_map;
    const auto draw_map_button = [&](const Rect& rect, std::string_view label) {
        if (rect.empty()) {
            return;
        }
        draw_chooser_button(canvas, rect, label, false);
    };
    draw_map_button(open_rect, "OPEN FULL MAP");
    draw_map_button(copy_rect, "COPY MAP");
    if (!map.notice.empty()) {
        const int notice_width =
            Canvas::text_width(map.notice, FontRole::MonoSmall);
        canvas.text(panel.x + panel.width - 18 - notice_width,
                    panel.y + panel.height - 31, map.notice,
                    ui::theme::kAccent, FontRole::MonoSmall);
    }
}

void DebuggerSurface::Impl::draw_project_editor(Canvas& canvas) {
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect panel = layout.project_editor_panel;
    canvas.fill(panel, ui::theme::kPanel);
    canvas.frame(panel, ui::theme::kBorder);
    canvas.fill(Rect{panel.x, panel.y, panel.width, 3}, ui::theme::kAccent);

    const int left = panel.x + 28;
    const int inner = panel.width - 56;
    const int card_left = left + 18;
    const int card_inner = inner - 36;
    const Rect content = layout.project_editor_content;

    // Header: PROJECT label, name, target badge, path, pinned return control.
    canvas.text(left, panel.y + 12, "PROJECT", ui::theme::kDim,
                FontRole::MonoSmall);
    const std::string name =
        project::resolve_name(editor.draft, editor.location.root);
    canvas.text(left, panel.y + 26, clip(name, inner - 360, FontRole::UiBold),
                ui::theme::kText, FontRole::UiBold, 2);
    {
        const std::string badge_text =
            editor.has_catalog && !editor.catalog.display_name.empty()
                ? editor.catalog.display_name
                : editor.draft.target;
        const int badge_x =
            left + Canvas::text_width(name, FontRole::UiBold, 2) + 16;
        const int badge_w =
            Canvas::text_width(badge_text, FontRole::MonoSmall) + 16;
        const Rect badge{badge_x, panel.y + 31, badge_w, 20};
        canvas.fill(badge, ui::theme::kPanelAlt);
        canvas.frame(badge, editor.has_catalog ? ui::theme::kAccent
                                               : ui::theme::kBad);
        canvas.text(badge.x + 8, badge.y + 3, badge_text,
                    editor.has_catalog ? ui::theme::kAccent : ui::theme::kBad,
                    FontRole::MonoSmall);
    }
    {
        const std::string path =
            editor.location.file.empty()
                ? display_folder(editor.location.root)
                : display_folder(editor.location.root) + "/" +
                      path_basename(editor.location.file);
        canvas.text(left, panel.y + 58,
                    clip(path + "   " +
                             (project_editor_dirty() ? "UNSAVED CHANGES" : "saved"),
                         inner - 280, FontRole::MonoSmall),
                    project_editor_dirty() ? ui::theme::kBad : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.project_editor_return,
                        editor_return_label(), false);
    canvas.fill(Rect{left, panel.y + 74, inner, 1}, ui::theme::kBorder);

    // Section jump anchors (not mode tabs): clicking one scrolls the editor.
    const std::array<std::string_view, 5> anchor_labels{
        "01 PROJECT", "02 SOURCES", "03 RUNTIME & LIBRARIES", "04 BOOT",
        "05 BUILD"};
    for (std::size_t index = 0; index < anchor_labels.size(); ++index) {
        const Rect& anchor = layout.project_editor_anchors[index];
        if (anchor.empty()) {
            continue;
        }
        const bool active = editor.section == static_cast<int>(index);
        canvas.fill(anchor, active ? ui::theme::kPanelAlt : ui::theme::kPanel);
        canvas.frame(anchor, active ? ui::theme::kAccent : ui::theme::kBorder);
        canvas.text(anchor.x + 8, anchor.y + 6, anchor_labels[index],
                    active ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    {
        // Direct Memory Map jump chip: appears in the same row once the Build
        // card has a map; clicking it scrolls the one editor to the map heading.
        const Rect& map_anchor = layout.project_editor_map_anchor;
        if (!map_anchor.empty() &&
            !layout.project_editor_map_anchor_label.empty()) {
            canvas.fill(map_anchor, ui::theme::kPanelAlt);
            canvas.frame(map_anchor, ui::theme::kAccent);
            canvas.text(map_anchor.x + 8, map_anchor.y + 6,
                        layout.project_editor_map_anchor_label,
                        ui::theme::kAccent, FontRole::MonoSmall);
        }
    }
    canvas.fill(Rect{left, panel.y + 114, inner, 1}, ui::theme::kBorder);

    // Card backgrounds: one per visible card slice, drawn inside the viewport.
    for (int index = 0; index < 5; ++index) {
        if (index == 3 && editor_anchor_offsets[3] == editor_anchor_offsets[4]) {
            continue;  // no Boot card for this target
        }
        const int top = editor_anchor_offsets[static_cast<std::size_t>(index)];
        int bottom = index < 4
                         ? editor_anchor_offsets[static_cast<std::size_t>(index + 1)]
                         : editor.content_height;
        bottom -= 14;
        if (index == 3) {
            bottom = editor_anchor_offsets[4] - 14;
        }
        if (bottom <= top) {
            continue;
        }
        const int screen_top = content.y + top - editor.scroll;
        const int screen_bottom = content.y + bottom - editor.scroll;
        const int y0 = std::max(content.y, screen_top);
        const int y1 = std::min(content.y + content.height, screen_bottom);
        if (y1 <= y0) {
            continue;
        }
        canvas.fill(Rect{left, y0, inner, y1 - y0}, ui::theme::kBackground);
        if (screen_top >= content.y &&
            screen_bottom <= content.y + content.height) {
            canvas.frame(Rect{left, screen_top, inner, screen_bottom - screen_top},
                         ui::theme::kBorder);
        }
    }

    const auto card_top_screen = [&](int index) {
        return content.y +
               editor_anchor_offsets[static_cast<std::size_t>(index)] -
               editor.scroll;
    };
    const auto draw_card_heading = [&](int index, std::string_view title,
                                       std::string_view right_text) {
        const int y = card_top_screen(index);
        if (y < content.y || y + 20 > content.y + content.height) {
            return;
        }
        canvas.text(card_left, y + 14, title, ui::theme::kText,
                    FontRole::UiBold);
        if (!right_text.empty()) {
            const int rw = Canvas::text_width(right_text, FontRole::MonoSmall);
            canvas.text(card_left + card_inner - rw, y + 16, right_text,
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    };
    const auto field = [&](const Rect& rect, int field_id) {
        if (rect.empty()) {
            return;
        }
        const bool active = editor.editing && editor.edit_field == field_id;
        canvas.fill(rect, ui::theme::kPanelAlt);
        canvas.frame(rect, active ? ui::theme::kAccent : ui::theme::kBorder);
        std::string value = active ? editor.edit_buffer + "_"
                                   : editor_field_value(field_id);
        if (value.empty()) {
            if (field_id == static_cast<int>(EditorField::Output) ||
                field_id == static_cast<int>(EditorField::Entry) ||
                field_id == static_cast<int>(EditorField::Base)) {
                value = "(default)";
            } else if (field_id == static_cast<int>(EditorField::Includes) ||
                       field_id == static_cast<int>(EditorField::Defines)) {
                value = "(none)";
            }
        }
        canvas.text(rect.x + 8, rect.y + 4,
                    clip(value, rect.width - 16, FontRole::MonoSmall),
                    value == "(default)" || value == "(none)" ? ui::theme::kDim
                                                              : ui::theme::kText,
                    FontRole::MonoSmall);
    };
    const auto small_label = [&](const Rect& rect, std::string_view text) {
        if (rect.empty() || rect.y - 15 < content.y) {
            return;
        }
        canvas.text(rect.x, rect.y - 15, text, ui::theme::kDim,
                    FontRole::MonoSmall);
    };

    // ---- PROJECT card ------------------------------------------------------
    draw_card_heading(
        0, "PROJECT",
        "single target - " +
            (editor.has_catalog && !editor.catalog.display_name.empty()
                 ? editor.catalog.display_name
                 : editor.draft.target));
    small_label(layout.project_editor_name, "NAME");
    field(layout.project_editor_name, static_cast<int>(EditorField::Name));
    small_label(layout.project_editor_description, "DESCRIPTION");
    field(layout.project_editor_description,
          static_cast<int>(EditorField::Description));
    small_label(layout.project_editor_build_root, "BUILD ROOT");
    field(layout.project_editor_build_root,
          static_cast<int>(EditorField::BuildRoot));
    small_label(layout.project_editor_output, "OUTPUT");
    field(layout.project_editor_output, static_cast<int>(EditorField::Output));
    if (!layout.project_editor_name.empty()) {
        // TARGET badge and ROOT sit in the same summary row as NAME, as on the
        // approved mockup: target is a badge, not an editable field.
        const Rect name_rect = layout.project_editor_name;
        canvas.text(name_rect.x + 284, name_rect.y - 15, "TARGET",
                    ui::theme::kDim, FontRole::MonoSmall);
        {
            const std::string badge_text =
                editor.has_catalog && !editor.catalog.display_name.empty()
                    ? editor.catalog.display_name
                    : editor.draft.target;
            const Rect badge{name_rect.x + 284, name_rect.y,
                             Canvas::text_width(badge_text, FontRole::MonoSmall) + 16,
                             24};
            canvas.fill(badge, ui::theme::kPanelAlt);
            canvas.frame(badge, ui::theme::kAccent);
            canvas.text(badge.x + 8, badge.y + 4, badge_text,
                        ui::theme::kAccent, FontRole::MonoSmall);
        }
        canvas.text(name_rect.x + 454, name_rect.y - 15, "ROOT", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(name_rect.x + 454, name_rect.y + 4,
                    clip(display_folder(editor.location.root), 170,
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
    }
    if (!editor.has_catalog && !editor.catalog_error.empty()) {
        canvas.text(card_left, layout.project_editor_description.y + 34,
                    clip("target catalog: " + editor.catalog_error, card_inner,
                         FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    }
    if (editor.multi && layout.project_editor_profile_count > 0) {
        int index = 0;
        for (const std::string& id :
             project::target_profile_ids(editor.multi_draft)) {
            if (index >= layout.project_editor_profile_count) {
                break;
            }
            const Rect row = layout.project_editor_profile_rows[
                static_cast<std::size_t>(index)];
            if (!row.empty()) {
                const bool selected = id == editor.draft.target;
                canvas.fill(row, selected ? ui::theme::kPanelAlt
                                          : ui::theme::kPanel);
                canvas.frame(row, selected ? ui::theme::kAccent
                                           : ui::theme::kBorder);
                canvas.text(row.x + 8, row.y + 4,
                            (selected ? "(o) " : "( ) ") + id,
                            selected ? ui::theme::kText : ui::theme::kDim,
                            FontRole::MonoSmall);
            }
            ++index;
        }
    }

    // ---- SOURCES card ------------------------------------------------------
    draw_card_heading(
        1, "SOURCES",
        std::to_string(editor.draft.sources.size()) + " files - " +
            std::to_string(editor.source_selected.size()) + " selected");
    if (!layout.project_editor_add_files.empty()) {
        const auto source_button = [&](const Rect& rect, std::string_view label,
                                       bool primary = false) {
            if (rect.empty()) {
                return;
            }
            if (primary) {
                canvas.fill(rect, ui::theme::kAccent);
                canvas.text(rect.x + 10, rect.y + 5, label,
                            ui::theme::kBackground, FontRole::MonoSmall);
            } else {
                draw_chooser_button(canvas, rect, label, false);
            }
        };
        source_button(layout.project_editor_add_files, "+ ADD FILES...", true);
        source_button(layout.project_editor_add_folder, "ADD FOLDER...");
        source_button(layout.project_editor_remove, "REMOVE SELECTED");
        source_button(layout.project_editor_move_up, "MOVE UP");
        source_button(layout.project_editor_move_down, "MOVE DOWN");
        const std::string hint = "Click rows or the boxes to multi-select";
        const int hint_w = Canvas::text_width(hint, FontRole::MonoSmall);
        if (layout.project_editor_add_files.y + 8 >= content.y) {
            canvas.text(card_left + card_inner - hint_w,
                        layout.project_editor_add_files.y + 8, hint,
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    for (int row = 0; row < layout.project_editor_source_row_count; ++row) {
        const Rect rect =
            layout.project_editor_source_rows[static_cast<std::size_t>(row)];
        if (rect.empty()) {
            continue;
        }
        const int index = layout.project_editor_source_first + row;
        if (index < 0 ||
            index >= static_cast<int>(editor.draft.sources.size())) {
            continue;
        }
        const std::string& path = editor.draft.sources[static_cast<std::size_t>(index)];
        const bool selected =
            editor.source_selected.find(index) != editor.source_selected.end();
        const bool missing = !project_file_exists(editor.location.root, path);
        if (selected || editor.source_cursor == index) {
            canvas.fill(rect, ui::theme::kPanelAlt);
        }
        if (selected) {
            canvas.frame(rect, ui::theme::kAccent);
        }
        canvas.text(rect.x + 6, rect.y + 4, "::", ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(rect.x + 26, rect.y + 4, selected ? "[x]" : "[ ]",
                    selected ? ui::theme::kAccent : ui::theme::kDim,
                    FontRole::MonoSmall);
        canvas.text(rect.x + 60, rect.y + 4,
                    clip(path_basename(path), 180, FontRole::MonoSmall),
                    missing ? ui::theme::kBad : ui::theme::kText,
                    FontRole::MonoSmall);
        canvas.text(rect.x + 260, rect.y + 4,
                    clip(path, rect.width - 400, FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
        if (missing) {
            canvas.text(rect.x + rect.width - 80, rect.y + 4, "missing",
                        ui::theme::kBad, FontRole::MonoSmall);
        }
        canvas.text(rect.x + rect.width - 22, rect.y + 4, "x",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    {
        const int count = static_cast<int>(editor.draft.sources.size());
        const int rows_y = card_top_screen(1) + 84 + count * 26 + 10;
        if (rows_y >= content.y && rows_y + 18 <= content.y + content.height) {
            const int selected_count =
                static_cast<int>(editor.source_selected.size());
            std::string note;
            if (count == 0) {
                note = "No sources yet. Use ADD FILES... or ADD FOLDER...; "
                       "files are referenced, never copied or deleted.";
            } else {
                note = "ADD FILES opens a multi-select picker - select several "
                       "units at once. Files are referenced, never copied or "
                       "deleted.";
                if (selected_count > 0) {
                    note += "   " + std::to_string(selected_count) + " selected.";
                }
            }
            canvas.text(card_left, rows_y, clip(note, card_inner, FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    if (!editor.draft.external.empty()) {
        const int source_count = static_cast<int>(editor.draft.sources.size());
        const int external_count =
            static_cast<int>(editor.draft.external.size());
        const int external_top =
            card_top_screen(1) + 84 + source_count * 26 + 36;
        if (external_top >= content.y &&
            external_top + 18 <= content.y + content.height) {
            canvas.text(card_left, external_top + 2,
                        "EXTERNAL SOURCES - " +
                            std::to_string(external_count) +
                            (external_count == 1 ? " entry" : " entries"),
                        ui::theme::kAccent, FontRole::MonoSmall);
        }
        for (int row = 0; row < layout.project_editor_external_row_count;
             ++row) {
            const Rect rect = layout
                                  .project_editor_external_rows
                                      [static_cast<std::size_t>(row)];
            if (rect.empty()) {
                continue;
            }
            const int index =
                layout.project_editor_external_row_first + row;
            if (index < 0 ||
                index >= static_cast<int>(editor.draft.external.size())) {
                continue;
            }
            const project::ExternalEntry& entry =
                editor.draft.external[static_cast<std::size_t>(index)];
            if (editor.external_cursor == index) {
                canvas.fill(rect, ui::theme::kPanelAlt);
                canvas.frame(rect, ui::theme::kAccent);
            }
            canvas.text(rect.x + 8, rect.y + 4,
                        clip(entry.path, 280, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
            canvas.text(rect.x + 300, rect.y + 4,
                        clip(entry.reason, rect.width - 310,
                             FontRole::MonoSmall),
                        ui::theme::kStats, FontRole::MonoSmall);
        }
        draw_chooser_button(canvas, layout.project_editor_edit_external_path,
                            "EDIT PATH", false);
        draw_chooser_button(canvas, layout.project_editor_edit_external_reason,
                            "EDIT REASON", false);
        draw_chooser_button(canvas, layout.project_editor_remove_external,
                            "REMOVE ENTRY", false);
    }

    // ---- RUNTIME & LIBRARIES card -----------------------------------------
    draw_card_heading(
        2, "RUNTIME & LIBRARIES",
        editor.has_catalog
            ? "rendered from the " + upper_text(editor.draft.target) +
                  " target catalog"
            : "target catalog unavailable");
    {
        const std::vector<CatalogItemRow> entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "libraries",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        const auto draw_group_rows = [&](const std::vector<CatalogItemRow>& rows,
                                         const std::vector<Rect>& rects) {
            for (std::size_t index = 0;
                 index < rows.size() && index < rects.size(); ++index) {
                const Rect& rect = rects[index];
                if (rect.empty()) {
                    continue;
                }
                const CatalogItemRow& entry = rows[index];
                const bool first_in_group =
                    index == 0 || rows[index - 1].group_id != entry.group_id;
                if (first_in_group && rect.y - 24 >= content.y) {
                    canvas.text(rect.x + 12, rect.y - 24,
                                upper_text(entry.group_label) + " - " +
                                    (entry.one_of ? "CHOOSE ONE"
                                                  : "MULTI-SELECT"),
                                ui::theme::kDim, FontRole::MonoSmall);
                }
                canvas.fill(rect, entry.selected ? ui::theme::kPanelAlt
                                                 : ui::theme::kPanel);
                canvas.frame(rect, entry.selected ? ui::theme::kAccent
                                                  : ui::theme::kBorder);
                const std::string marker =
                    entry.one_of ? (entry.selected ? "(o)" : "( )")
                                 : (entry.selected ? "[x]" : "[ ]");
                canvas.text(rect.x + 14, rect.y + 8, marker,
                            entry.selected ? ui::theme::kAccent
                                           : ui::theme::kDim,
                            FontRole::MonoSmall);
                std::string label = entry.label;
                if (entry.is_default) {
                    label += "   [default]";
                }
                if (entry.has_fallback) {
                    label += "   [fallback: " + entry.fallback + "]";
                }
                if (entry.far_calls) {
                    label += "   [far calls]";
                }
                canvas.text(rect.x + 48, rect.y + 8,
                            clip(label, rect.width - 64, FontRole::MonoSmall),
                            ui::theme::kText, FontRole::MonoSmall);
                const std::vector<std::string> description_lines =
                    wrap_log_lines(entry.description, rect.width - 64,
                                   FontRole::MonoSmall);
                const int line_height =
                    std::max(1, Canvas::text_height(FontRole::MonoSmall));
                const int line_count = std::max(
                    1, static_cast<int>(description_lines.size()));
                for (int line = 0; line < line_count; ++line) {
                    const std::string& text =
                        line < static_cast<int>(description_lines.size())
                            ? description_lines[static_cast<std::size_t>(line)]
                            : std::string();
                    canvas.text(rect.x + 48, rect.y + 27 + line * line_height,
                                clip(text, rect.width - 64, FontRole::MonoSmall),
                                ui::theme::kDim, FontRole::MonoSmall);
                }
            }
        };
        if (entries.empty()) {
            const int y = card_top_screen(2) + 50;
            if (y >= content.y && y + 18 <= content.y + content.height) {
                canvas.text(card_left, y,
                            editor.has_catalog
                                ? "(the catalog declares no library groups)"
                                : "(the target catalog is unavailable; no library "
                                  "groups can be drawn)",
                            ui::theme::kDim, FontRole::MonoSmall);
            }
        } else {
            draw_group_rows(entries, layout.project_editor_library_items);
        }
    }
    {
        // CUSTOM OBJECTS heading, rows and hint.
        int heading_y = -1;
        if (layout.project_editor_object_row_count > 0 &&
            !layout.project_editor_object_rows[0].empty()) {
            heading_y = layout.project_editor_object_rows[0].y - 26;
        } else if (!layout.project_editor_add_object.empty()) {
            heading_y = layout.project_editor_add_object.y - 36;
        }
        if (heading_y >= content.y &&
            heading_y + 18 <= content.y + content.height) {
            canvas.text(card_left, heading_y, "CUSTOM OBJECTS - ORDERED",
                        ui::theme::kDim, FontRole::MonoSmall);
            const std::string right =
                std::to_string(editor.draft.custom_objects.size()) +
                " object(s) - linked after the selected libraries";
            const int rw = Canvas::text_width(right, FontRole::MonoSmall);
            canvas.text(card_left + card_inner - rw, heading_y, right,
                        ui::theme::kDim, FontRole::MonoSmall);
        }
        for (int row = 0; row < layout.project_editor_object_row_count; ++row) {
            const Rect rect =
                layout.project_editor_object_rows[static_cast<std::size_t>(row)];
            if (rect.empty()) {
                continue;
            }
            const int index = layout.project_editor_object_first + row;
            if (index < 0 ||
                index >= static_cast<int>(editor.draft.custom_objects.size())) {
                continue;
            }
            const std::string& path =
                editor.draft.custom_objects[static_cast<std::size_t>(index)];
            const bool selected = editor.object_cursor == index;
            if (selected) {
                canvas.fill(rect, ui::theme::kPanelAlt);
                canvas.frame(rect, ui::theme::kAccent);
            }
            canvas.text(rect.x + 6, rect.y + 4, "::", ui::theme::kDim,
                        FontRole::MonoSmall);
            canvas.text(rect.x + 28, rect.y + 4,
                        clip(path, rect.width - 160, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
            canvas.text(rect.x + rect.width - 100, rect.y + 4, "custom",
                        ui::theme::kDim, FontRole::MonoSmall);
            canvas.text(rect.x + rect.width - 22, rect.y + 4, "x",
                        ui::theme::kDim, FontRole::MonoSmall);
        }
        if (!layout.project_editor_add_object.empty()) {
            draw_chooser_button(canvas, layout.project_editor_add_object,
                                "+ ADD OBJECT...", false);
            draw_chooser_button(canvas, layout.project_editor_move_object_up,
                                "MOVE UP", false);
            draw_chooser_button(canvas, layout.project_editor_move_object_down,
                                "MOVE DOWN", false);
            draw_chooser_button(canvas, layout.project_editor_remove_object,
                                "REMOVE", false);
            const int note_y = layout.project_editor_add_object.y + 34;
            if (note_y >= content.y && note_y + 18 <= content.y + content.height) {
                canvas.text(card_left, note_y,
                            "Custom objects are linked after the selected "
                            "libraries. Outside files get an external entry "
                            "with a reason automatically; edit it under "
                            "EXTERNAL SOURCES.",
                            ui::theme::kDim, FontRole::MonoSmall);
            }
        }
    }

    // ---- BOOT card ---------------------------------------------------------
    if (editor_anchor_offsets[3] != editor_anchor_offsets[4]) {
        draw_card_heading(3, "BOOT",
                          editor.draft.target +
                              " catalog - kernel + user image pair");
        const std::vector<CatalogItemRow> entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "boot",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        for (std::size_t index = 0;
             index < entries.size() && index < layout.project_editor_boot_items.size();
             ++index) {
            const Rect& rect = layout.project_editor_boot_items[index];
            if (rect.empty()) {
                continue;
            }
            const CatalogItemRow& entry = entries[index];
            const bool first_in_group =
                index == 0 || entries[index - 1].group_id != entry.group_id;
            if (first_in_group && rect.y - 24 >= content.y) {
                canvas.text(rect.x + 12, rect.y - 24,
                            upper_text(entry.group_label) + " - CHOOSE ONE",
                            ui::theme::kDim, FontRole::MonoSmall);
            }
            canvas.fill(rect, entry.selected ? ui::theme::kPanelAlt
                                             : ui::theme::kPanel);
            canvas.frame(rect, entry.selected ? ui::theme::kAccent
                                              : ui::theme::kBorder);
            canvas.text(rect.x + 14, rect.y + 8,
                        entry.selected ? "(o)" : "( )",
                        entry.selected ? ui::theme::kAccent : ui::theme::kDim,
                        FontRole::MonoSmall);
            canvas.text(rect.x + 48, rect.y + 8,
                        clip(entry.label, rect.width - 64, FontRole::MonoSmall),
                        ui::theme::kText, FontRole::MonoSmall);
            canvas.text(rect.x + 48, rect.y + 27,
                        clip(entry.description, rect.width - 64,
                             FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }

    // ---- BUILD card --------------------------------------------------------
    draw_card_heading(4, "BUILD",
                      editor.draft.target + " - " +
                          ((editor.has_catalog &&
                            editor.draft.selections.single("kernel") == "minimal")
                               ? "user image + kernel"
                               : "user image"));
    {
        const Rect opt = layout.project_editor_optimization;
        if (!opt.empty()) {
            canvas.text(opt.x - 112, opt.y + 4, "OPTIMIZATION",
                        ui::theme::kDim, FontRole::MonoSmall);
            canvas.fill(opt, ui::theme::kPanelAlt);
            canvas.frame(opt, ui::theme::kBorder);
            canvas.text(opt.x + 8, opt.y + 4, editor.draft.optimization,
                        ui::theme::kText, FontRole::MonoSmall);
            canvas.text(opt.x + opt.width - 14, opt.y + 4, "v",
                        ui::theme::kDim, FontRole::MonoSmall);
            if (editor.has_catalog) {
                std::string levels;
                for (const std::string& level : editor.catalog.optimization_levels) {
                    if (!levels.empty()) {
                        levels += " ";
                    }
                    levels += level;
                }
                const std::string hint = "catalog: " + levels;
                if (opt.x + opt.width + 12 + Canvas::text_width(hint, FontRole::MonoSmall) <
                    card_left + card_inner - 150) {
                    canvas.text(opt.x + opt.width + 12, opt.y + 4, hint,
                                ui::theme::kDim, FontRole::MonoSmall);
                }
            }
        }
        const auto toggle = [&](const Rect& rect, std::string_view label,
                                bool on, bool available = true) {
            if (rect.empty()) {
                return;
            }
            canvas.text(rect.x - 78, rect.y + 4, label,
                        available ? ui::theme::kDim : ui::theme::kBad,
                        FontRole::MonoSmall);
            canvas.fill(rect, ui::theme::kPanelAlt);
            canvas.frame(rect, on ? ui::theme::kAccent : ui::theme::kBorder);
            canvas.text(rect.x + 8, rect.y + 4, on ? "ON" : "OFF",
                        on ? ui::theme::kAccent : ui::theme::kDim,
                        FontRole::MonoSmall);
        };
        toggle(layout.project_editor_listings, "LISTINGS",
               editor.draft.listings,
               !editor.has_catalog || editor.catalog.supports_listings);
        toggle(layout.project_editor_far_calls, "FAR CALLS",
               editor.draft.far_calls);
        small_label(layout.project_editor_build_output, "OUTPUT");
        field(layout.project_editor_build_output,
              static_cast<int>(EditorField::Output));
        small_label(layout.project_editor_entry, "ENTRY");
        field(layout.project_editor_entry, static_cast<int>(EditorField::Entry));
        small_label(layout.project_editor_base, "BASE");
        field(layout.project_editor_base, static_cast<int>(EditorField::Base));
        small_label(layout.project_editor_includes, "INCLUDES");
        field(layout.project_editor_includes,
              static_cast<int>(EditorField::Includes));
        small_label(layout.project_editor_defines, "DEFINES");
        field(layout.project_editor_defines, static_cast<int>(EditorField::Defines));
    }
    {
        const auto active = [this](ProjectEditorState::BuildAction action) {
            return editor.build_running && editor.build_action == action;
        };
        if (!layout.project_editor_build_debug.empty()) {
            const bool build_active = editor.build_running &&
                                      (editor.build_action ==
                                           ProjectEditorState::BuildAction::Build ||
                                       editor.build_action ==
                                           ProjectEditorState::BuildAction::BuildDebug ||
                                       editor.build_action ==
                                           ProjectEditorState::BuildAction::External);
            if (build_active) {
                canvas.fill(layout.project_editor_build_debug,
                            ui::theme::kAccent);
                canvas.text(layout.project_editor_build_debug.x + 10,
                            layout.project_editor_build_debug.y + 5,
                            "BUILD & DEBUG", ui::theme::kBackground,
                            FontRole::MonoSmall);
            } else {
                draw_chooser_button(canvas, layout.project_editor_build_debug,
                                    "BUILD & DEBUG", false);
            }
        }
        if (!layout.project_editor_build.empty()) {
            const bool build_active =
                editor.build_running &&
                (editor.build_action == ProjectEditorState::BuildAction::Build ||
                 editor.build_action == ProjectEditorState::BuildAction::BuildDebug);
            draw_chooser_button(canvas, layout.project_editor_build, "BUILD",
                                build_active);
        }
        if (!layout.project_editor_clean.empty()) {
            draw_chooser_button(canvas, layout.project_editor_clean, "CLEAN",
                                active(ProjectEditorState::BuildAction::Clean));
        }
        if (!layout.project_editor_build_all.empty()) {
            draw_chooser_button(canvas, layout.project_editor_build_all,
                                "BUILD ALL", false);
        }
        if (!layout.project_editor_external.empty()) {
            draw_chooser_button(canvas, layout.project_editor_external,
                                "EXTERNAL BUILD", false,
                                active(ProjectEditorState::BuildAction::External));
        }
        if (!layout.project_editor_log_button.empty()) {
            draw_chooser_button(canvas, layout.project_editor_log_button, "LOG",
                                false);
        }
    }
    {
        // One-line status: sits just above the action strip when that strip is
        // visible; the inline log preview follows the buttons.
        const Rect first_button = layout.project_editor_build_debug;
        if (!first_button.empty()) {
            std::string status = editor.build_status;
            if (status.empty()) {
                status = "not built yet";
            }
            Color colour = ui::theme::kDim;
            if (status.find("succeeded") != std::string::npos) {
                colour = ui::theme::kGood;
            } else if (status.find("failed") != std::string::npos ||
                       status.find("not built") != std::string::npos ||
                       status.find("load failed") != std::string::npos) {
                colour = ui::theme::kBad;
            } else if (!status.empty()) {
                colour = ui::theme::kText;
            }
            canvas.text(card_left, first_button.y - 28,
                        clip(status, card_inner, FontRole::MonoSmall), colour,
                        FontRole::MonoSmall);
            const int preview_y = first_button.y + 26 + 22;
            if (!editor.build_log.empty()) {
                const std::vector<std::string> lines =
                    wrap_log_lines(editor.build_log, card_inner - 20,
                                   FontRole::MonoSmall);
                const int shown = std::min<int>(static_cast<int>(lines.size()), 8);
                const int box_height = shown * 16 + 14;
                const Rect box{card_left, preview_y, card_inner, box_height};
                if (box.y + box.height <= content.y + content.height) {
                    canvas.fill(box, ui::theme::kBackground);
                    canvas.frame(box, ui::theme::kBorder);
                    for (int index = 0; index < shown; ++index) {
                        canvas.text(box.x + 8, box.y + 6 + index * 16,
                                    lines[static_cast<std::size_t>(index)],
                                    ui::theme::kText, FontRole::MonoSmall);
                    }
                }
            }
        }
    }
    draw_project_editor_map(canvas);
    if (!layout.project_editor_scrollbar.empty() &&
        !layout.project_editor_scrollbar_thumb.empty()) {
        canvas.fill(layout.project_editor_scrollbar, ui::theme::kPanelAlt);
        canvas.fill(layout.project_editor_scrollbar_thumb, ui::theme::kAccent);
    }

    // Footer: error/status line on the left, SAVE / SAVE AS... / CANCEL.
    {
        const int footer_y = layout.project_editor_save.y;
        const int hint_y = footer_y - 20;
        if (!editor.error.empty()) {
            canvas.text(left, hint_y,
                        clip("error: " + editor.error, inner - 300,
                             FontRole::MonoSmall),
                        ui::theme::kBad, FontRole::MonoSmall);
        } else if (!editor.build_error.empty()) {
            canvas.text(left, hint_y,
                        clip("build: " + editor.build_error, inner - 300,
                             FontRole::MonoSmall),
                        ui::theme::kBad, FontRole::MonoSmall);
        } else if (!editor.build_status.empty()) {
            canvas.text(left, hint_y,
                        clip(editor.build_status, inner - 300,
                             FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
        } else {
            canvas.text(left, hint_y,
                        "scroll or click a section anchor - Esc: close (asks to "
                        "save)",
                        ui::theme::kDim, FontRole::MonoSmall);
        }
    }
    draw_chooser_button(canvas, layout.project_editor_cancel, "CANCEL", false);
    draw_chooser_button(canvas, layout.project_editor_save_as, "SAVE AS...",
                        false);
    draw_chooser_button(canvas, layout.project_editor_save, "SAVE", false);
}

void DebuggerSurface::Impl::draw_project_editor_full_map(Canvas& canvas) {
    if (!editor.map.full_open) {
        return;
    }
    const Rect card = layout.project_editor_full_map_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 20;
    const bool kernel_tab = editor.map.tab == 1 && editor.map.kernel_present;
    const ImageMap& model = kernel_tab ? editor.map.kernel : editor.map.program;
    const std::string title =
        std::string("MEMORY MAP - FULL MAP") +
        (editor.map.kernel_present
             ? (kernel_tab ? " - KERNEL" : " - PROGRAM")
             : std::string());
    canvas.text(left, card.y + 14, title, ui::theme::kText, FontRole::UiBold);
    canvas.text(left + Canvas::text_width(title, FontRole::UiBold) + 16,
                card.y + 17,
                "read-only; raw linker map; Ctrl+C or COPY MAP copies all",
                ui::theme::kDim, FontRole::MonoSmall);

    const Rect content = layout.project_editor_full_map_content;
    canvas.fill(content, ui::theme::kBackground);
    canvas.frame(content, ui::theme::kBorder);
    const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
    const int visible_lines = std::max(1, content.height / line_step);
    const std::vector<std::string> lines =
        model.raw.empty()
            ? std::vector<std::string>{"(the raw map is unavailable)"}
            : wrap_log_lines(model.raw, content.width - 16, FontRole::MonoSmall);
    const int max_scroll =
        std::max(0, static_cast<int>(lines.size()) - visible_lines);
    editor.map.full_scroll = std::clamp(editor.map.full_scroll, 0, max_scroll);
    const int first = editor.map.full_scroll;
    const int last = std::min(static_cast<int>(lines.size()),
                              first + visible_lines);
    for (int index = first; index < last; ++index) {
        const int y = content.y + 6 + (index - first) * line_step;
        canvas.text(content.x + 8, y, lines[static_cast<std::size_t>(index)],
                    ui::theme::kText, FontRole::MonoSmall);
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
    if (!editor.map.notice.empty()) {
        canvas.text(left, hint_y,
                    clip(editor.map.notice, card.width - 40, FontRole::MonoSmall),
                    ui::theme::kAccent, FontRole::MonoSmall);
    } else {
        canvas.text(left, hint_y,
                    "PageUp/PageDown or Up/Down scrolls. COPY MAP puts the raw "
                    "map text on the clipboard.",
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.project_editor_full_map_close, "CLOSE",
                        false);
    draw_chooser_button(canvas, layout.project_editor_full_map_copy, "COPY MAP",
                        false);
}

void DebuggerSurface::Impl::draw_project_editor_save_as(Canvas& canvas) {
    if (!editor.save_as.open) {
        return;
    }
    const Rect card = layout.project_editor_save_as_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 24;
    canvas.text(left, card.y + 18, "SAVE AS PROJECT", ui::theme::kText,
                FontRole::UiBold);
    canvas.text(left, card.y + 46,
                editor.multi
                    ? "Choose the profile to activate, then the folder. The "
                      "whole document is saved as .krproj."
                    : "Choose the target, then the folder. The file extension "
                      "follows the target.",
                ui::theme::kDim, FontRole::MonoSmall);
    const std::vector<std::string> rows = editor_save_as_target_rows();
    if (rows.empty()) {
        canvas.text(left, card.y + 100, "(no target catalogs are installed)",
                    ui::theme::kBad, FontRole::MonoSmall);
    }
    for (std::size_t index = 0;
         index < rows.size() && index < layout.project_editor_save_as_targets.size();
         ++index) {
        const Rect row = layout.project_editor_save_as_targets[index];
        const bool selected =
            static_cast<int>(index) == editor.save_as.cursor;
        canvas.fill(row, selected ? ui::theme::kPanelAlt : ui::theme::kPanel);
        canvas.frame(row, selected ? ui::theme::kAccent : ui::theme::kBorder);
        canvas.text(row.x + 10, row.y + 7, rows[index],
                    selected ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    if (!editor.save_as.targets.empty()) {
        const int cursor = std::clamp(
            editor.save_as.cursor, 0,
            static_cast<int>(editor.save_as.targets.size()) - 1);
        const std::string chosen =
            editor.save_as.targets[static_cast<std::size_t>(cursor)];
        std::string file;
        if (editor.multi) {
            file = project::resolve_name(editor.draft, editor.location.root) +
                   ".krproj";
        } else if (const std::string_view ext =
                       project::project_extension_for(chosen);
                   !ext.empty()) {
            file = project::resolve_name(editor.draft, editor.location.root) +
                   std::string(ext);
        }
        canvas.text(left, layout.project_editor_save_as_confirm.y - 24,
                    clip("file: " + file +
                             (editor.multi
                                  ? "   (the whole document is written; other "
                                    "profiles are kept)"
                                  : "   (selections are revalidated against the "
                                    "chosen target; unknown IDs reset with a "
                                    "warning)"),
                         card.width - 48, FontRole::MonoSmall),
                    ui::theme::kDim, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.project_editor_save_as_cancel, "CANCEL",
                        false);
    draw_chooser_button(canvas, layout.project_editor_save_as_confirm,
                        "CHOOSE FOLDER & SAVE", true);
    if (!layout.project_editor_save_as_multi.empty()) {
        draw_chooser_button(canvas, layout.project_editor_save_as_multi,
                            "SAVE MULTI (.krproj)", false);
    }
}

void DebuggerSurface::Impl::draw_project_editor_confirm(Canvas& canvas) {
    if (!editor.confirm) {
        return;
    }
    const Rect card = layout.project_editor_confirm_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    canvas.text(card.x + 24, card.y + 20, "UNSAVED PROJECT CHANGES",
                ui::theme::kText, FontRole::UiBold);
    canvas.text(card.x + 24, card.y + 50,
                "Save your changes before leaving the project editor?",
                ui::theme::kDim, FontRole::MonoSmall);
    const std::string detail =
        "dirty draft: " +
        project::resolve_name(editor.draft, editor.location.root);
    canvas.text(card.x + 24, card.y + 70,
                clip(detail, card.width - 48, FontRole::MonoSmall),
                ui::theme::kStats, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_editor_confirm_save, "SAVE",
                        editor.confirm_focus == 0);
    draw_chooser_button(canvas, layout.project_editor_confirm_discard,
                        "DISCARD", editor.confirm_focus == 1);
    draw_chooser_button(canvas, layout.project_editor_confirm_cancel, "CANCEL",
                        editor.confirm_focus == 2);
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
                clip("This argv comes from the project file and runs as "
                     "arbitrary code.",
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
                std::string("TRUST & RUN records the trust and executes the "
                            "command; CANCEL runs nothing.") +
                    (editor.external_debug ? " This is BUILD & DEBUG: the image "
                                             "loads after it succeeds."
                                           : ""),
                ui::theme::kBad, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_editor_external_trust,
                        "TRUST & RUN", editor.external_focus == 0);
    draw_chooser_button(canvas, layout.project_editor_external_cancel, "CANCEL",
                        editor.external_focus == 1);
}

void DebuggerSurface::Impl::draw_project_editor_external_prompt(
    Canvas& canvas) {
    if (!editor.external_prompt.open) {
        return;
    }
    const Rect card = layout.project_editor_external_prompt_panel;
    const ExternalPromptState& prompt = editor.external_prompt;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 24;
    std::string title;
    std::string hint;
    if (prompt.kind == ExternalPromptState::Kind::AddReason) {
        title = "EXTERNAL SOURCE REASON";
        hint = "One or more selected files are outside the project root. "
               "This reason is required and is saved with each new external "
               "entry.";
    } else if (prompt.kind == ExternalPromptState::Kind::EditPath) {
        title = "EDIT EXTERNAL PATH";
        hint = "The path may be project-relative with leading .. or an absolute "
               "path; the saved document is validated before it is written.";
    } else {
        title = "EDIT EXTERNAL REASON";
        hint = "The reason is required and explains why this path lives outside "
               "the project root.";
    }
    canvas.text(left, card.y + 18, title, ui::theme::kText, FontRole::UiBold);
    canvas.text(left, card.y + 46, clip(hint, card.width - 48, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    if (prompt.kind == ExternalPromptState::Kind::AddReason &&
        !prompt.pending.external_paths.empty()) {
        std::string files = std::to_string(prompt.pending.external_paths.size()) +
                            " outside file(s): " +
                            prompt.pending.external_paths.front();
        if (prompt.pending.external_paths.size() > 1) {
            files += " (+" +
                     std::to_string(prompt.pending.external_paths.size() - 1) +
                     " more)";
        }
        canvas.text(left, card.y + 66,
                    clip(files, card.width - 48, FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
    } else if (prompt.entry >= 0 &&
               prompt.entry < static_cast<int>(editor.draft.external.size())) {
        const project::ExternalEntry& entry =
            editor.draft.external[static_cast<std::size_t>(prompt.entry)];
        canvas.text(left, card.y + 66,
                    clip("entry: " + entry.path + "   " + entry.reason,
                         card.width - 48, FontRole::MonoSmall),
                    ui::theme::kStats, FontRole::MonoSmall);
    }
    const Rect field = layout.project_editor_external_prompt_field;
    canvas.fill(field, ui::theme::kPanelAlt);
    canvas.frame(field, ui::theme::kAccent);
    const std::string value =
        prompt.buffer.empty()
            ? std::string(prompt.kind == ExternalPromptState::Kind::EditPath
                              ? "(required external path)"
                              : "(required reason)")
            : prompt.buffer + "_";
    canvas.text(field.x + 8, field.y + 6,
                clip(value, field.width - 16, FontRole::MonoSmall),
                prompt.buffer.empty() ? ui::theme::kDim : ui::theme::kText,
                FontRole::MonoSmall);
    if (!prompt.error.empty()) {
        canvas.text(left, field.y + field.height + 12,
                    clip(prompt.error, card.width - 48, FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    }
    const bool add = prompt.kind == ExternalPromptState::Kind::AddReason;
    draw_chooser_button(canvas, layout.project_editor_external_prompt_confirm,
                        add ? "ADD" : "APPLY", true);
    draw_chooser_button(canvas, layout.project_editor_external_prompt_cancel,
                        "CANCEL", false);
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
    editor.build_log_scroll = std::clamp(editor.build_log_scroll, 0, max_scroll);
    const int first = editor.build_log_scroll;
    const int last =
        std::min(static_cast<int>(lines.size()), first + visible_lines);
    for (int index = first; index < last; ++index) {
        const int y = content.y + 6 + (index - first) * line_step;
        canvas.text(content.x + 8, y, lines[static_cast<std::size_t>(index)],
                    ui::theme::kText, FontRole::MonoSmall);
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
    draw_chooser_button(canvas, layout.project_editor_log_copy, "COPY", false);
}

// --- PROJECT picker ---------------------------------------------------------

void DebuggerSurface::Impl::open_project_picker() {
    if (project_editor_available()) {
        open_project_editor(0);
        return;
    }
    project_picker_error.clear();
    project_picker_open = true;
    project_picker_focus = 0;
    recompute_layout();
}

void DebuggerSurface::Impl::close_project_picker() {
    project_picker_open = false;
    project_picker_error.clear();
    project_picker_focus = 0;
    recompute_layout();
}

void DebuggerSurface::Impl::draw_project_picker(Canvas& canvas) {
    if (!project_picker_open) {
        return;
    }
    const Rect card = layout.project_picker_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 24;
    canvas.text(left, card.y + 18, "PROJECT", ui::theme::kText,
                FontRole::UiBold);
    canvas.text(left, card.y + 44,
                "No project is open. Open one or create a new project.",
                ui::theme::kDim, FontRole::MonoSmall);
    draw_chooser_button(canvas, layout.project_picker_open, "OPEN PROJECT...",
                        project_picker_focus == 0);
    draw_chooser_button(canvas, layout.project_picker_new, "NEW PROJECT...",
                        project_picker_focus == 1);
    draw_chooser_button(canvas, layout.project_picker_cancel, "CANCEL",
                        project_picker_focus == 2);
    if (!project_picker_error.empty()) {
        canvas.text(left, layout.project_picker_cancel.y - 24,
                    clip("error: " + project_picker_error, card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    }
}

void DebuggerSurface::Impl::project_picker_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.project_picker_cancel.contains(event.x, event.y)) {
        close_project_picker();
        return;
    }
    if (layout.project_picker_open.contains(event.x, event.y)) {
        project_picker_error.clear();
        std::string error;
        if (host->open_project_dialog(error)) {
            if (project_editor_available()) {
                project_picker_open = false;
                open_project_editor(0);
            }
            return;
        }
        if (begin_legacy_prompt()) {
            return;
        }
        project_picker_error =
            error.empty() ? "the project was not opened" : error;
        recompute_layout();
        return;
    }
    if (layout.project_picker_new.contains(event.x, event.y)) {
        project_picker_open = false;
        // Same path as Home's New Project: the wizard card opens immediately
        // with an empty root; CHOOSE FOLDER inside the card is the picker.
        home_new_project();
        recompute_layout();
    }
}

bool DebuggerSurface::Impl::project_picker_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        close_project_picker();
        return true;
    }
    if (event.key == platform::key::Tab || event.key == platform::key::Up ||
        event.key == platform::key::Down ||
        event.key == platform::key::Left || event.key == platform::key::Right) {
        project_picker_focus = (project_picker_focus + 3 +
                                (event.key == platform::key::Up ||
                                         event.key == platform::key::Left
                                     ? 2
                                     : 1)) %
                               3;
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::Enter) {
        if (project_picker_focus == 2) {
            close_project_picker();
            return true;
        }
        platform::Event synthetic;
        synthetic.kind = platform::Event::Kind::MouseDown;
        const Rect target = project_picker_focus == 0
                                ? layout.project_picker_open
                                : layout.project_picker_new;
        synthetic.x = target.x + 4;
        synthetic.y = target.y + 4;
        synthetic.button = 0;
        project_picker_click(synthetic);
        return true;
    }
    return true;
}

// --- Legacy v1 migration prompt --------------------------------------------

bool DebuggerSurface::Impl::begin_legacy_prompt() {
    std::string file;
    std::vector<std::string> choices;
    if (!host->pending_legacy_migration(file, choices)) {
        return false;
    }
    if (choices.empty()) {
        choices = project::target_ids();
    }
    legacy_prompt = LegacyPromptState{};
    legacy_prompt.open = true;
    legacy_prompt.file = file;
    legacy_prompt.targets = std::move(choices);
    legacy_prompt.cursor = 0;
    project_picker_open = false;
    project_picker_error.clear();
    recompute_layout();
    return true;
}

void DebuggerSurface::Impl::legacy_prompt_select(int index) {
    if (index < 0 ||
        index >= static_cast<int>(legacy_prompt.targets.size())) {
        return;
    }
    legacy_prompt.cursor = index;
    legacy_prompt.error.clear();
    recompute_layout();
}

void DebuggerSurface::Impl::legacy_prompt_cancel() {
    host->cancel_legacy_migration();
    legacy_prompt = LegacyPromptState{};
    recompute_layout();
}

void DebuggerSurface::Impl::legacy_prompt_confirm() {
    if (!legacy_prompt.open ||
        legacy_prompt.targets.empty()) {
        return;
    }
    const int cursor = std::clamp(
        legacy_prompt.cursor, 0,
        static_cast<int>(legacy_prompt.targets.size()) - 1);
    const std::string target = legacy_prompt.targets[static_cast<std::size_t>(cursor)];
    std::string error;
    if (!host->migrate_legacy_project(legacy_prompt.file, target, error)) {
        legacy_prompt.error =
            error.empty() ? "the legacy project could not be converted" : error;
        recompute_layout();
        return;
    }
    legacy_prompt = LegacyPromptState{};
    project_picker_open = false;
    if (project_editor_available()) {
        open_project_editor(0);
    } else {
        recompute_layout();
    }
}

void DebuggerSurface::Impl::draw_legacy_prompt(Canvas& canvas) {
    if (!legacy_prompt.open) {
        return;
    }
    canvas.fill(Rect{0, 0, width, height}, ui::theme::kBackground);
    const Rect card = layout.legacy_prompt_panel;
    canvas.fill(card, ui::theme::kPanel);
    canvas.frame(card, ui::theme::kAccent);
    canvas.fill(Rect{card.x, card.y, card.width, 3}, ui::theme::kAccent);
    const int left = card.x + 24;
    canvas.text(left, card.y + 18, "CONVERT LEGACY PROJECT", ui::theme::kText,
                FontRole::UiBold);
    canvas.text(left, card.y + 46,
                clip("Version 1 project: " + host_path(legacy_prompt.file),
                     card.width - 48, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    canvas.text(left, card.y + 68,
                clip("Choose one target. The document is saved as "
                     "<name>.<target>.proj and the old .krproj is kept as .bak; "
                     "manual library objects become custom objects with a warning.",
                     card.width - 48, FontRole::MonoSmall),
                ui::theme::kDim, FontRole::MonoSmall);
    for (std::size_t index = 0;
         index < legacy_prompt.targets.size() &&
         index < layout.legacy_prompt_targets.size();
         ++index) {
        const Rect row = layout.legacy_prompt_targets[index];
        const bool selected =
            static_cast<int>(index) == legacy_prompt.cursor;
        canvas.fill(row, selected ? ui::theme::kPanelAlt : ui::theme::kPanel);
        canvas.frame(row, selected ? ui::theme::kAccent : ui::theme::kBorder);
        const std::string& id = legacy_prompt.targets[index];
        const CatalogEntry& entry = catalog_entry(id);
        canvas.text(row.x + 10, row.y + 7,
                    std::string(selected ? "(o) " : "( ) ") + id +
                        (entry.ok ? "   " + entry.catalog.display_name +
                                        "   " +
                                        std::string(project::project_extension_for(id))
                                  : "   catalog unavailable"),
                    selected ? ui::theme::kText : ui::theme::kDim,
                    FontRole::MonoSmall);
    }
    if (!legacy_prompt.error.empty()) {
        canvas.text(left, layout.legacy_prompt_confirm.y - 26,
                    clip("error: " + legacy_prompt.error, card.width - 48,
                         FontRole::MonoSmall),
                    ui::theme::kBad, FontRole::MonoSmall);
    }
    draw_chooser_button(canvas, layout.legacy_prompt_cancel, "CANCEL", false);
    draw_chooser_button(canvas, layout.legacy_prompt_confirm, "CONVERT & SAVE",
                        true);
}

void DebuggerSurface::Impl::legacy_prompt_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (layout.legacy_prompt_cancel.contains(event.x, event.y)) {
        legacy_prompt_cancel();
        return;
    }
    if (layout.legacy_prompt_confirm.contains(event.x, event.y)) {
        legacy_prompt_confirm();
        return;
    }
    for (int index = 0;
         index < static_cast<int>(legacy_prompt.targets.size()) &&
         index < static_cast<int>(layout.legacy_prompt_targets.size());
         ++index) {
        if (layout.legacy_prompt_targets[static_cast<std::size_t>(index)]
                .contains(event.x, event.y)) {
            legacy_prompt_select(index);
            return;
        }
    }
}

bool DebuggerSurface::Impl::legacy_prompt_key(const platform::Event& event) {
    if (event.key == platform::key::Escape) {
        legacy_prompt_cancel();
        return true;
    }
    const int count = static_cast<int>(legacy_prompt.targets.size());
    if (event.key == platform::key::Up && count > 0) {
        legacy_prompt_select(std::max(0, legacy_prompt.cursor - 1));
        return true;
    }
    if (event.key == platform::key::Down && count > 0) {
        legacy_prompt_select(std::min(count - 1, legacy_prompt.cursor + 1));
        return true;
    }
    if (event.key == platform::key::Enter) {
        legacy_prompt_confirm();
        return true;
    }
    return true;
}

// --- Editor input -----------------------------------------------------------

void DebuggerSurface::Impl::project_editor_click(const platform::Event& event) {
    if (event.button != 0) {
        return;
    }
    if (editor.map.full_open) {
        if (layout.project_editor_full_map_copy.contains(event.x, event.y)) {
            project_editor_copy_map(true);
            return;
        }
        if (layout.project_editor_full_map_close.contains(event.x, event.y)) {
            project_editor_close_full_map();
            return;
        }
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
    if (editor.external_prompt.open) {
        if (layout.project_editor_external_prompt_confirm.contains(event.x,
                                                                   event.y)) {
            project_editor_confirm_external_prompt();
            return;
        }
        if (layout.project_editor_external_prompt_cancel.contains(event.x,
                                                                  event.y)) {
            project_editor_cancel_external_prompt();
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
                editor.error =
                    error.empty() ? "the external build command was not trusted"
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
    if (editor.save_as.open) {
        for (int index = 0;
             index < static_cast<int>(editor.save_as.targets.size()) &&
             index < static_cast<int>(layout.project_editor_save_as_targets.size());
             ++index) {
            if (layout.project_editor_save_as_targets[static_cast<std::size_t>(
                    index)]
                    .contains(event.x, event.y)) {
                editor.save_as.cursor = index;
                recompute_layout();
                return;
            }
        }
        if (layout.project_editor_save_as_confirm.contains(event.x, event.y)) {
            project_editor_confirm_save_as();
            return;
        }
        if (!layout.project_editor_save_as_multi.empty() &&
            layout.project_editor_save_as_multi.contains(event.x, event.y)) {
            project_editor_confirm_save_as_multi();
            return;
        }
        if (layout.project_editor_save_as_cancel.contains(event.x, event.y)) {
            editor.save_as.open = false;
            recompute_layout();
            return;
        }
        return;
    }

    if (editor.editing) {
        project_editor_commit_edit();
    }
    // Pinned return control and footer actions.
    if (layout.project_editor_return.contains(event.x, event.y) ||
        layout.project_editor_cancel.contains(event.x, event.y)) {
        project_editor_request_close();
        return;
    }
    if (layout.project_editor_save.contains(event.x, event.y)) {
        project_editor_save();
        return;
    }
    if (layout.project_editor_save_as.contains(event.x, event.y)) {
        project_editor_open_save_as();
        return;
    }
    for (std::size_t index = 0; index < layout.project_editor_anchors.size();
         ++index) {
        if (layout.project_editor_anchors[index].contains(event.x, event.y)) {
            project_editor_jump_to(static_cast<int>(index));
            return;
        }
    }
    if (!layout.project_editor_scrollbar.empty() &&
        layout.project_editor_scrollbar.contains(event.x, event.y)) {
        const int viewport = layout.project_editor_content.height;
        const int max_scroll =
            std::max(0, editor.content_height - viewport);
        if (layout.project_editor_scrollbar_thumb.contains(event.x,
                                                            event.y)) {
            editor_scrollbar_dragging = true;
            editor_scrollbar_drag_y = event.y;
            editor_scrollbar_drag_scroll = editor.scroll;
        } else {
            // Clicking the track pages toward the click (standard scrollbar).
            const int page = std::max(80, viewport - 80);
            const int dir =
                event.y < layout.project_editor_scrollbar_thumb.y ? -1 : 1;
            editor.scroll =
                std::clamp(editor.scroll + dir * page, 0, max_scroll);
            recompute_layout();
        }
        return;
    }
    if (!layout.project_editor_map_anchor.empty() &&
        layout.project_editor_map_anchor.contains(event.x, event.y)) {
        project_editor_scroll_to_map();
        return;
    }

    // Project card fields.
    const auto field_clicked = [&](const Rect& rect, EditorField field) {
        if (!rect.empty() && rect.contains(event.x, event.y)) {
            project_editor_begin_edit(static_cast<int>(field));
            return true;
        }
        return false;
    };
    if (field_clicked(layout.project_editor_name, EditorField::Name) ||
        field_clicked(layout.project_editor_description,
                      EditorField::Description) ||
        field_clicked(layout.project_editor_build_root,
                      EditorField::BuildRoot) ||
        field_clicked(layout.project_editor_output, EditorField::Output)) {
        return;
    }
    if (editor.multi) {
        const std::vector<std::string> profiles =
            project::target_profile_ids(editor.multi_draft);
        for (int index = 0; index < layout.project_editor_profile_count;
             ++index) {
            if (layout.project_editor_profile_rows[static_cast<std::size_t>(
                    index)]
                .contains(event.x, event.y)) {
                if (index < static_cast<int>(profiles.size())) {
                    project_editor_select_profile(
                        profiles[static_cast<std::size_t>(index)]);
                }
                return;
            }
        }
    }

    // Sources card.
    if (layout.project_editor_add_files.contains(event.x, event.y)) {
        project_editor_add_sources();
        return;
    }
    if (layout.project_editor_add_folder.contains(event.x, event.y)) {
        project_editor_add_folder();
        return;
    }
    if (layout.project_editor_remove.contains(event.x, event.y)) {
        project_editor_remove_selected_sources();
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
    for (int row = 0; row < layout.project_editor_source_row_count; ++row) {
        if (layout.project_editor_source_rows[static_cast<std::size_t>(row)]
                .contains(event.x, event.y)) {
            project_editor_toggle_source(layout.project_editor_source_first + row);
            return;
        }
    }
    for (int row = 0; row < layout.project_editor_external_row_count; ++row) {
        if (layout.project_editor_external_rows[static_cast<std::size_t>(row)]
                .contains(event.x, event.y)) {
            project_editor_select_external(
                layout.project_editor_external_row_first + row);
            return;
        }
    }
    if (layout.project_editor_edit_external_path.contains(event.x, event.y)) {
        project_editor_begin_external_prompt(
            ExternalPromptState::Kind::EditPath, editor.external_cursor);
        return;
    }
    if (layout.project_editor_edit_external_reason.contains(event.x, event.y)) {
        project_editor_begin_external_prompt(
            ExternalPromptState::Kind::EditReason, editor.external_cursor);
        return;
    }
    if (layout.project_editor_remove_external.contains(event.x, event.y)) {
        project_editor_remove_external();
        return;
    }

    // Runtime & Libraries card: catalog group items, then custom objects.
    {
        const std::vector<CatalogItemRow> entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "libraries",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        for (std::size_t index = 0;
             index < entries.size() &&
             index < layout.project_editor_library_items.size();
             ++index) {
            if (layout.project_editor_library_items[index].contains(event.x,
                                                                     event.y)) {
                project_editor_toggle_group_item(entries[index].group_id,
                                                 entries[index].item_id);
                return;
            }
        }
        for (int row = 0; row < layout.project_editor_object_row_count; ++row) {
            if (layout.project_editor_object_rows[static_cast<std::size_t>(row)]
                    .contains(event.x, event.y)) {
                editor.object_cursor =
                    layout.project_editor_object_first + row;
                recompute_layout();
                return;
            }
        }
        if (layout.project_editor_add_object.contains(event.x, event.y)) {
            project_editor_add_object();
            return;
        }
        if (layout.project_editor_remove_object.contains(event.x, event.y)) {
            project_editor_remove_object();
            return;
        }
        if (layout.project_editor_move_object_up.contains(event.x, event.y)) {
            project_editor_move_object(-1);
            return;
        }
        if (layout.project_editor_move_object_down.contains(event.x, event.y)) {
            project_editor_move_object(1);
            return;
        }
    }

    // Boot card.
    {
        const std::vector<CatalogItemRow> entries =
            editor.has_catalog
                ? catalog_section_rows(editor.catalog, "boot",
                                       editor.draft.selections)
                : std::vector<CatalogItemRow>{};
        for (std::size_t index = 0;
             index < entries.size() &&
             index < layout.project_editor_boot_items.size();
             ++index) {
            if (layout.project_editor_boot_items[index].contains(event.x,
                                                                  event.y)) {
                project_editor_toggle_group_item(entries[index].group_id,
                                                 entries[index].item_id);
                return;
            }
        }
    }

    // Build card.
    if (!layout.project_editor_optimization.empty() &&
        layout.project_editor_optimization.contains(event.x, event.y)) {
        if (editor.has_catalog &&
            !editor.catalog.optimization_levels.empty()) {
            const std::vector<std::string>& levels =
                editor.catalog.optimization_levels;
            const auto found =
                std::find(levels.begin(), levels.end(), editor.draft.optimization);
            const std::size_t next =
                found == levels.end()
                    ? 0
                    : (static_cast<std::size_t>(found - levels.begin()) + 1) %
                          levels.size();
            editor.draft.optimization = levels[next];
            (void)project_editor_validate();
            recompute_layout();
        }
        return;
    }
    if (!layout.project_editor_listings.empty() &&
        layout.project_editor_listings.contains(event.x, event.y)) {
        editor.draft.listings = !editor.draft.listings;
        (void)project_editor_validate();
        recompute_layout();
        return;
    }
    if (!layout.project_editor_far_calls.empty() &&
        layout.project_editor_far_calls.contains(event.x, event.y)) {
        editor.draft.far_calls = !editor.draft.far_calls;
        (void)project_editor_validate();
        recompute_layout();
        return;
    }
    if (field_clicked(layout.project_editor_build_output, EditorField::Output) ||
        field_clicked(layout.project_editor_entry, EditorField::Entry) ||
        field_clicked(layout.project_editor_base, EditorField::Base) ||
        field_clicked(layout.project_editor_includes, EditorField::Includes) ||
        field_clicked(layout.project_editor_defines, EditorField::Defines)) {
        return;
    }
    if (layout.project_editor_build_debug.contains(event.x, event.y)) {
        project_editor_run_build(false, true);
        return;
    }
    if (layout.project_editor_build.contains(event.x, event.y)) {
        project_editor_run_build(false, false);
        return;
    }
    if (!layout.project_editor_build_all.empty() &&
        layout.project_editor_build_all.contains(event.x, event.y)) {
        project_editor_run_build_all();
        return;
    }
    if (layout.project_editor_clean.contains(event.x, event.y)) {
        project_editor_run_build(true, false);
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
    if (layout.project_editor_map_program_tab.contains(event.x, event.y)) {
        project_editor_choose_map_tab(0);
        return;
    }
    if (layout.project_editor_map_kernel_tab.contains(event.x, event.y)) {
        project_editor_choose_map_tab(1);
        return;
    }
    if (layout.project_editor_open_map.contains(event.x, event.y)) {
        project_editor_open_full_map();
        return;
    }
    if (layout.project_editor_copy_map.contains(event.x, event.y)) {
        project_editor_copy_map(false);
        return;
    }
}

bool DebuggerSurface::Impl::project_editor_key(const platform::Event& event) {
    if (editor.map.full_open) {
        if (event.key == platform::key::Escape) {
            project_editor_close_full_map();
            return true;
        }
        if (event.control &&
            (event.character == 'c' || event.character == 'C' ||
             event.key == 'C')) {
            project_editor_copy_map(true);
            return true;
        }
        const int line_step = Canvas::text_height(FontRole::MonoSmall) + 2;
        const int visible_lines = std::max(
            1, layout.project_editor_full_map_content.height / line_step);
        const ImageMap& model =
            editor.map.tab == 1 && editor.map.kernel_present ? editor.map.kernel
                                                           : editor.map.program;
        const int line_count =
            static_cast<int>(wrap_log_lines(model.raw, 900, FontRole::MonoSmall)
                                 .size());
        const int max_scroll = std::max(0, line_count - visible_lines);
        if (event.key == platform::key::PageUp ||
            event.key == platform::key::Up) {
            editor.map.full_scroll = std::max(0, editor.map.full_scroll - visible_lines);
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::PageDown ||
            event.key == platform::key::Down) {
            editor.map.full_scroll =
                std::min(max_scroll, editor.map.full_scroll + visible_lines);
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Home) {
            editor.map.full_scroll = 0;
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::End) {
            editor.map.full_scroll = max_scroll;
            recompute_layout();
            return true;
        }
        return true;
    }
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
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::PageDown ||
            event.key == platform::key::Down) {
            editor.build_log_scroll =
                std::min(max_scroll, editor.build_log_scroll + visible_lines);
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Home) {
            editor.build_log_scroll = 0;
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::End) {
            editor.build_log_scroll = max_scroll;
            recompute_layout();
            return true;
        }
        return true;
    }
    if (editor.external_prompt.open) {
        if (event.key == platform::key::Escape) {
            project_editor_cancel_external_prompt();
            return true;
        }
        if (event.key == platform::key::Enter) {
            project_editor_confirm_external_prompt();
            return true;
        }
        if (event.key == platform::key::Backspace) {
            if (!editor.external_prompt.buffer.empty()) {
                editor.external_prompt.buffer.pop_back();
                recompute_layout();
            }
            return true;
        }
        const int character = event_character(event);
        if (character >= 32 && character < 127) {
            editor.external_prompt.buffer.push_back(static_cast<char>(character));
            recompute_layout();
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
                        error.empty()
                            ? "the external build command was not trusted"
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
    if (editor.save_as.open) {
        if (event.key == platform::key::Escape) {
            editor.save_as.open = false;
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Up && !editor.save_as.targets.empty()) {
            editor.save_as.cursor = std::max(0, editor.save_as.cursor - 1);
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Down && !editor.save_as.targets.empty()) {
            editor.save_as.cursor = std::min(
                static_cast<int>(editor.save_as.targets.size()) - 1,
                editor.save_as.cursor + 1);
            recompute_layout();
            return true;
        }
        if (event.key == platform::key::Enter) {
            project_editor_confirm_save_as();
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
    // The anchors are jump links: Tab advances to the next present section.
    const auto present_anchor = [this](int index) {
        return index >= 0 && index < 5 &&
               !layout.project_editor_anchors[static_cast<std::size_t>(index)]
                    .empty();
    };
    if (event.key == platform::key::Tab) {
        int next = (editor.section + 1) % 5;
        for (int tries = 0; tries < 5 && !present_anchor(next); ++tries) {
            next = (next + 1) % 5;
        }
        project_editor_jump_to(next);
        return true;
    }
    const int step = 48;
    const int page = std::max(80, layout.project_editor_content.height - 80);
    const int max_scroll =
        std::max(0, editor.content_height - layout.project_editor_content.height);
    if (event.key == platform::key::Up) {
        editor.scroll = std::max(0, editor.scroll - step);
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::Down) {
        editor.scroll = std::min(max_scroll, editor.scroll + step);
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::PageUp) {
        editor.scroll = std::max(0, editor.scroll - page);
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::PageDown) {
        editor.scroll = std::min(max_scroll, editor.scroll + page);
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::Home) {
        editor.scroll = 0;
        recompute_layout();
        return true;
    }
    if (event.key == platform::key::End) {
        editor.scroll = max_scroll;
        recompute_layout();
        return true;
    }
    // Delete removes the selected sources while the Sources card is the focus.
    if (event.key == platform::key::Delete && editor.section == 1 &&
        !editor.source_selected.empty()) {
        project_editor_remove_selected_sources();
        return true;
    }
    return true;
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
    const DisasmColumns columns = disasm_columns(rect);
    const int mnemonic_x = columns.mnemonic_x;
    const int comment_x = columns.comment_x;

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
                    memory_base + static_cast<std::uint64_t>(index) * 16U;
                const int byte_x = rect.x + 8 + memory_byte_prefix_width();
                const int byte_width = memory_byte_cell_width();
                for (int column = 0; column < 16; ++column) {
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
    const std::vector<MemberView> members = inspector_members();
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

std::vector<MemberView> DebuggerSurface::Impl::inspector_members() const {
    std::vector<MemberView> members =
        inspector_member ? session->members(inspector_member_view)
                         : session->members(inspector_variable);
    // A pointer's direct child is the synthetic "*" pointee. Right-clicking
    // "this : ptr<T>" should show T's members directly, not a dead {...} row.
    if (members.size() == 1 && members.front().name == "*" &&
        members.front().has_children) {
        return session->members(members.front());
    }
    return members;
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
        if (row.kind == StateRow::Kind::Register) {
            // Label and value are drawn separately: writable values are bright
            // and read-only values dimmed; the inline edit replaces only the
            // value and shows a caret bar at the edit cursor.
            const int x = row.rect.x;
            canvas.text(x, y,
                        clip(row.label_text, text_width, FontRole::MonoSmall),
                        ui::theme::kDim, FontRole::MonoSmall);
            const int value_x =
                x + Canvas::text_width(row.label_text + "  ",
                                       FontRole::MonoSmall);
            const int available =
                std::max(0, text_width - (value_x - rect.x));
            if (state_edit_matches(row)) {
                canvas.text(value_x, y,
                            clip(state_edit.buffer, available,
                                 FontRole::MonoSmall),
                            ui::theme::kText, FontRole::MonoSmall);
                const int cursor = std::clamp(
                    state_edit.cursor, 0,
                    static_cast<int>(state_edit.buffer.size()));
                const int caret_x =
                    value_x +
                    Canvas::text_width(
                        std::string_view(state_edit.buffer)
                            .substr(0, static_cast<std::size_t>(cursor)),
                        FontRole::MonoSmall);
                canvas.fill(Rect{caret_x, y + 1, 2,
                                 std::max(1, row_height() - 2)},
                            ui::theme::kAccent);
            } else {
                const Color value_color =
                    !row.writable
                        ? ui::theme::kDim
                        : (row.accent ? ui::theme::kAccent
                                      : ui::theme::kText);
                canvas.text(value_x, y,
                            clip(row.value_text, available,
                                 FontRole::MonoSmall),
                            value_color, FontRole::MonoSmall);
            }
            continue;
        }
        std::string text = row.text;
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

void DebuggerSurface::Impl::set_tooltip(std::string text, int anchor_x,
                                        int anchor_y) {
    tooltip_text = std::move(text);
    tooltip_lines.clear();
    const int line_height =
        std::max(16, Canvas::text_height(FontRole::MonoSmall) + 2);
    if (tooltip_text.find('\n') == std::string::npos) {
        // Non-instruction tooltips stay one line with the historical metrics.
        const int tooltip_width = std::clamp(
            Canvas::text_width(tooltip_text, FontRole::MonoSmall) + 12, 80, 480);
        const int x =
            std::clamp(anchor_x + 12, 0, std::max(0, width - tooltip_width));
        int y = anchor_y + 18;
        if (y + 20 > height) {
            y = anchor_y - 20 - 8;
        }
        y = std::clamp(y, 0, std::max(0, height - 20));
        tooltip_rect = Rect{x, y, tooltip_width, 20};
        tooltip_lines.push_back(tooltip_text);
        tooltip_visible = true;
        return;
    }

    // Multi-line (instruction) tooltip: wrap each logical line to the window,
    // auto-size the box to the wrapped text and keep it fully on screen. Each
    // logical line is wrapped independently so the signature and description
    // never run together.
    // ~300px keeps a three-line instruction tooltip readable without covering
    // the pane it explains; longer descriptions wrap instead of clipping.
    const int max_text_width = std::clamp(width - 24, 160, 300);
    std::string current;
    const auto append_word = [&](const std::string& word) {
        while (true) {
            if (current.empty()) {
                if (Canvas::text_width(word, FontRole::MonoSmall) <=
                    max_text_width) {
                    current = word;
                    return;
                }
                std::string chunk;
                for (char ch : word) {
                    const std::string candidate = chunk + ch;
                    if (!chunk.empty() &&
                        Canvas::text_width(candidate, FontRole::MonoSmall) >
                            max_text_width) {
                        tooltip_lines.push_back(chunk);
                        chunk.clear();
                    }
                    chunk.push_back(ch);
                }
                current = chunk;
                return;
            }
            const std::string candidate = current + " " + word;
            if (Canvas::text_width(candidate, FontRole::MonoSmall) <=
                max_text_width) {
                current = candidate;
                return;
            }
            tooltip_lines.push_back(current);
            current.clear();
        }
    };
    std::size_t start = 0;
    while (start <= tooltip_text.size()) {
        const std::size_t newline = tooltip_text.find('\n', start);
        std::string_view logical(
            tooltip_text.data() + start,
            (newline == std::string::npos ? tooltip_text.size() : newline) -
                start);
        if (!logical.empty() && logical.back() == '\r') {
            logical.remove_suffix(1);
        }
        if (logical.empty()) {
            if (!current.empty()) {
                tooltip_lines.push_back(current);
                current.clear();
            }
            tooltip_lines.emplace_back();
        } else {
            std::size_t pos = 0;
            while (pos < logical.size()) {
                while (pos < logical.size() && logical[pos] == ' ') {
                    ++pos;
                }
                if (pos >= logical.size()) {
                    break;
                }
                std::size_t end = pos;
                while (end < logical.size() && logical[end] != ' ') {
                    ++end;
                }
                append_word(std::string(logical.substr(pos, end - pos)));
                pos = end;
            }
            if (!current.empty()) {
                tooltip_lines.push_back(current);
                current.clear();
            }
        }
        if (newline == std::string::npos) {
            break;
        }
        start = newline + 1;
    }
    if (tooltip_lines.empty()) {
        tooltip_lines.emplace_back();
    }
    int text_width = 0;
    for (const std::string& line : tooltip_lines) {
        text_width =
            std::max(text_width,
                     Canvas::text_width(line, FontRole::MonoSmall));
    }
    const int box_width = std::min(std::max(80, text_width + 12), width - 8);
    const int box_height =
        static_cast<int>(tooltip_lines.size()) * line_height + 8;
    int x = anchor_x + 12;
    if (x + box_width > width - 4) {
        x = width - box_width - 4;
    }
    x = std::clamp(x, 4, std::max(4, width - box_width - 4));
    int y = anchor_y + 18;
    if (y + box_height > height - 4) {
        y = anchor_y - box_height - 8;
    }
    y = std::clamp(y, 4, std::max(4, height - box_height - 4));
    tooltip_rect = Rect{x, y, box_width, box_height};
    tooltip_visible = true;
}

void DebuggerSurface::Impl::draw_tooltip(Canvas& canvas) {
    if (!tooltip_visible || tooltip_text.empty()) {
        return;
    }
    canvas.fill(tooltip_rect, ui::theme::kPanel);
    canvas.frame(tooltip_rect, ui::theme::kAccent);
    const int line_height =
        tooltip_lines.size() > 1
            ? std::max(16, Canvas::text_height(FontRole::MonoSmall) + 2)
            : 20;
    int y = tooltip_rect.y + 4;
    for (const std::string& line : tooltip_lines) {
        canvas.text(tooltip_rect.x + 6, y,
                    clip(line, std::max(0, tooltip_rect.width - 12),
                         FontRole::MonoSmall),
                    ui::theme::kText, FontRole::MonoSmall);
        y += line_height;
    }
}

void DebuggerSurface::Impl::render(Canvas& canvas) {
    canvas.clear(ui::theme::kBackground);
    if (editor.open) {
        draw_project_editor(canvas);
        draw_project_editor_confirm(canvas);
        draw_project_editor_external(canvas);
        draw_project_editor_external_prompt(canvas);
        draw_project_editor_log(canvas);
        draw_project_editor_save_as(canvas);
        draw_project_editor_full_map(canvas);
        draw_legacy_prompt(canvas);
        return;
    }
    if (wizard.open) {
        draw_project_wizard(canvas);
        return;
    }
    if (chooser_shown()) {
        draw_home(canvas);
        // A LOAD/OPEN of an untrusted external project waits in front of Home:
        // the user picked the document from there.
        draw_project_load_confirm(canvas);
        draw_legacy_prompt(canvas);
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
    if (project_picker_open) {
        draw_project_picker(canvas);
    }
    draw_legacy_prompt(canvas);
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
        } else if (begin_legacy_prompt()) {
            // A v1 `.krproj`: the migration prompt owns the next step.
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
        // PROJECT is always present: with a project open it opens the editor
        // directly; otherwise it shows the Open Project / New Project picker.
        open_project_picker();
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
    if (legacy_prompt.open) {
        legacy_prompt_click(event);
        return;
    }
    if (load_confirm.visible) {
        project_load_confirm_click(event);
        return;
    }
    if (project_picker_open) {
        project_picker_click(event);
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
        home_mouse(event);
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
    if (state_edit.active) {
        // While a register value is being edited, a click inside the value
        // field places the caret; a click anywhere outside commits the edit
        // and ends it (then continues to whatever the click hit).
        Rect band;
        Rect value;
        Rect cell;
        if (state_edit_row_rects(band, value, cell)) {
            const int field_right =
                value.x +
                Canvas::text_width(state_edit.buffer, FontRole::MonoSmall) +
                Canvas::text_width("0", FontRole::MonoSmall) + 4;
            const bool inside_row =
                event.y >= band.y && event.y < band.y + band.height;
            const bool inside_field =
                event.x >= value.x - 2 && event.x <= field_right;
            if (inside_row && inside_field) {
                state_edit.cursor = state_edit_caret_for_x(event.x, value.x);
                return;
            }
        }
        commit_state_edit();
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
    // A scrollbar is an interactive control before any panel row beneath it:
    // rows span most of the panel width, so without this priority a click on
    // the variables/breakpoints/etc. thumb is swallowed as a row selection and
    // dragging can never begin. Handle it before the per-panel row hit tests.
    if (event.button == 0) {
        update_scroll(panel);
        const ScrollState& bar = scroll_state(panel);
        if (bar.content > bar.visible && bar.track.contains(event.x, event.y)) {
            scroll_click(panel, event.x, event.y);
            return;
        }
    }

    if (panel == SurfacePanel::Source) {
        // A click can arrive before the first render synced the source text
        // (headless interaction tests, or a debug session with no frame yet):
        // load the current file so gutter and context-menu rows hit-test the
        // real line count instead of an empty buffer.
        if (program.loaded && source_state.text.empty()) {
            sync_source();
        }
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
        const int column =
            event.x >= byte_x ? (event.x - byte_x) / memory_byte_cell_width()
                              : -1;
        if (row >= 0 && row < 16 && column >= 0 && column < 16) {
            memory_edit_byte = memory_base +
                               static_cast<std::uint64_t>(row + offset) * 16U +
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
                const std::vector<MemberView> members = inspector_members();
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
                // Exact-character hit boxes: only the label's or the value's
                // rendered characters count, not the empty rest of the cell.
                Rect label = row.label_rect;
                label.y -= offset * row_height();
                Rect value = row.value_rect;
                value.y -= offset * row_height();
                const bool on_label = label.contains(event.x, event.y);
                const bool on_value = value.contains(event.x, event.y);
                if (!on_label && !on_value) {
                    return;
                }
                if (event.button == 0) {
                    // Left-clicking the label or the value sends an integer
                    // register's value to the Memory pane; float/char/bool do
                    // not jump (there is no hex address in them).
                    if (state_integer_format(row.format)) {
                        ScalarValue current;
                        if (session->read_value(row.group, row.index, current)) {
                            memory_base = current.bits;
                            scroll_state(SurfacePanel::Memory).offset = 0;
                        }
                    }
                } else if (event.button == 1 && on_value && row.writable) {
                    // Right-clicking value characters (never the label) starts
                    // an inline edit, and only for a writable register.
                    begin_state_edit(row);
                }
                return;
            }
            if (row.kind == StateRow::Kind::Flag) {
                if (row.index < 0 ||
                    row.index >=
                        static_cast<int>(session->layout().flags.size())) {
                    return;
                }
                const FlagDef& flag = session->layout().flags[
                    static_cast<std::size_t>(row.index)];
                if (!flag.writable) {
                    // A read-only flag is never toggleable.
                    return;
                }
                std::uint64_t bits = 0;
                session->read_flags(bits);
                bits ^= 1ULL << flag.bit;
                session->write_flags(bits);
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
    editor_scrollbar_dragging = false;
}

void DebuggerSurface::Impl::mouse_move(const platform::Event& event) {
    if (editor.open) {
        if (editor_scrollbar_dragging) {
            const int max_scroll = std::max(
                0, editor.content_height - layout.project_editor_content.height);
            const int range = layout.project_editor_scrollbar.height -
                              layout.project_editor_scrollbar_thumb.height;
            if (range > 0) {
                const int delta = event.y - editor_scrollbar_drag_y;
                editor.scroll = std::clamp(
                    editor_scrollbar_drag_scroll +
                        delta * max_scroll / range,
                    0, max_scroll);
                recompute_layout();
            }
        }
        // The editor has no hover feedback; keep the debugger's panel focus and
        // tooltips from surviving behind the modal.
        home_hover = -1;
        tooltip_visible = false;
        return;
    }
    if (wizard.open) {
        // The wizard has no hover feedback; keep a stale Home hover from
        // surviving behind the modal.
        home_hover = -1;
        return;
    }
    if (chooser_shown()) {
        home_hover = home_row_at(event.x, event.y);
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
                    if (!def.writable) {
                        text += " / read-only";
                    }
                    break;
                }
            } else if (row.kind == StateRow::Kind::Flag &&
                       row.index >= 0 &&
                       row.index < static_cast<int>(session->layout().flags.size())) {
                const FlagDef& flag = session->layout().flags[
                    static_cast<std::size_t>(row.index)];
                text = flag.label + ": " + flag.description;
                if (!flag.writable) {
                    text += " / read-only";
                }
            } else if (row.kind == StateRow::Kind::Context) {
                text = "select this core or thread context";
            }
            break;
        }
    } else if (panel == SurfacePanel::Disassembly && program.loaded) {
        refresh_disassembly();
        update_scroll(SurfacePanel::Disassembly);
        const int row =
            (event.y - (layout.disassembly.y + 28)) / row_height();
        const int row_index =
            scroll_state(SurfacePanel::Disassembly).offset + row;
        if (row >= 0 && row < scroll_state(SurfacePanel::Disassembly).visible &&
            row_index >= 0 &&
            static_cast<std::size_t>(row_index) < disasm_entries.size()) {
            const DisasmEntry& entry =
                disasm_entries[static_cast<std::size_t>(row_index)];
            const std::uint64_t address = disasm_address_at(row);
            InstructionView instruction;
            if (entry.valid && address != 0 &&
                session->disassemble(address, instruction)) {
                // The row keeps its symbol comment in its own column; the
                // tooltip is the shared three-line help: the instruction text
                // exactly as rendered, its canonical placeholder signature and
                // the description.
                std::string actual = instruction.mnemonic;
                if (!instruction.operands.empty()) {
                    actual += " " + instruction.operands;
                }
                // Prefer the host's target id; a bare host with no selection
                // falls back to the loaded layout's name ("KR32"/...) so the
                // target-specific spelling/signature still resolves.
                const std::string active_target = host->active_target();
                const std::string target_id =
                    active_target.empty() ? session->layout().name
                                          : active_target;
                // The help target is only the mnemonic + arguments text, not
                // the address, byte columns, symbol comment or empty rest of
                // the disassembly row.
                const DisasmColumns columns = disasm_columns(layout.disassembly);
                const int available =
                    instruction.comment.empty()
                        ? layout.disassembly.x + layout.disassembly.width -
                              columns.mnemonic_x - 8
                        : columns.comment_x - columns.mnemonic_x - 8;
                const int target_width = std::min(
                    Canvas::text_width(actual, FontRole::MonoSmall),
                    std::max(0, available));
                const Rect target{columns.mnemonic_x,
                                  layout.disassembly.y + 28 + row * row_height(),
                                  target_width, row_height()};
                if (target.contains(event.x, event.y)) {
                    text = format_instruction_help(actual, instruction.mnemonic,
                                                   target_id);
                }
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
        set_tooltip(std::move(text), event.x, event.y);
    }
}

void DebuggerSurface::Impl::wheel(const platform::Event& event) {
    if (editor.open) {
        if (editor.map.full_open) {
            const int line_step =
                Canvas::text_height(FontRole::MonoSmall) + 2;
            const int visible_lines = std::max(
                1, layout.project_editor_full_map_content.height / line_step);
            const ImageMap& model =
                editor.map.tab == 1 && editor.map.kernel_present
                    ? editor.map.kernel
                    : editor.map.program;
            const int line_count = static_cast<int>(
                wrap_log_lines(model.raw, 900, FontRole::MonoSmall).size());
            const int max_scroll = std::max(0, line_count - visible_lines);
            editor.map.full_scroll = std::clamp(
                editor.map.full_scroll - event.wheel * 3, 0, max_scroll);
            recompute_layout();
            return;
        }
        if (editor.build_log_open) {
            const int line_step =
                Canvas::text_height(FontRole::MonoSmall) + 2;
            const int visible_lines = std::max(
                1, layout.project_editor_log_content.height / line_step);
            const int line_count = static_cast<int>(
                wrap_log_lines(editor.build_log,
                               layout.project_editor_log_content.width - 16,
                               FontRole::MonoSmall)
                    .size());
            const int max_scroll = std::max(0, line_count - visible_lines);
            editor.build_log_scroll = std::clamp(
                editor.build_log_scroll - event.wheel * 3, 0, max_scroll);
            recompute_layout();
            return;
        }
        if (editor.confirm || editor.external_confirm ||
            editor.save_as.open) {
            return;
        }
        const int max_scroll = std::max(
            0, editor.content_height - layout.project_editor_content.height);
        editor.scroll = std::clamp(editor.scroll - event.wheel * 60, 0,
                                   max_scroll);
        recompute_layout();
        return;
    }
    if (project_picker_open || legacy_prompt.open) {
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
    // Scrolling can change which row sits under the pointer: drop the hover
    // tooltip rather than leave it describing the row that just scrolled away.
    tooltip_visible = false;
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
    const auto flag = [&live](const char* id, bool fallback) {
        const auto found = live.values.find(id);
        if (found == live.values.end()) {
            return fallback;
        }
        if (const auto* value = std::get_if<bool>(&found->second)) {
            return *value;
        }
        return fallback;
    };
    com_scrollback_limit = std::max(0, integer("ui.com_scrollback", 5000));
    com_input_cap = std::max(0, integer("ui.com_input_cap", 4096));
    video_popout_width = std::max(160, integer("ui.video_popout_width", 640));
    video_popout_height = std::max(120, integer("ui.video_popout_height", 480));
    video_fit = text("ui.video_fit", "fit") != "one-to-one";
    auto_continue = flag("ui.auto_continue", true);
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
                                 FontRole::MonoSmall, 1, FontScope::Display,
                                 Rect{x, y, cell_width, cell_height});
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
    if (legacy_prompt.open) {
        return legacy_prompt_key(event);
    }
    if (load_confirm.visible) {
        return project_load_confirm_key(event);
    }
    if (project_picker_open) {
        return project_picker_key(event);
    }
    if (editor.open) {
        return project_editor_key(event);
    }
    if (wizard.open) {
        return wizard_key(event);
    }
    if (chooser_shown()) {
        return home_key(event);
    }
    // A key can scroll a pane or change state under the pointer; never leave a
    // stale hover tooltip on screen.
    tooltip_visible = false;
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
        const int count = static_cast<int>(state_edit.buffer.size());
        state_edit.cursor = std::clamp(state_edit.cursor, 0, count);
        switch (event.key) {
        case platform::key::Escape:
            // Escape cancels without writing anything.
            cancel_state_edit();
            return true;
        case platform::key::Enter:
            commit_state_edit();
            return true;
        case platform::key::Left:
            if (state_edit.cursor > 0) --state_edit.cursor;
            return true;
        case platform::key::Right:
            if (state_edit.cursor < count) ++state_edit.cursor;
            return true;
        case platform::key::Home:
            state_edit.cursor = 0;
            return true;
        case platform::key::End:
            state_edit.cursor = count;
            return true;
        case platform::key::Backspace:
            if (state_edit.cursor > 0) {
                state_edit.buffer.erase(
                    state_edit.buffer.begin() + (state_edit.cursor - 1));
                --state_edit.cursor;
            }
            return true;
        case platform::key::Delete:
            if (state_edit.cursor <
                static_cast<int>(state_edit.buffer.size())) {
                state_edit.buffer.erase(state_edit.buffer.begin() +
                                        state_edit.cursor);
            }
            return true;
        default:
            break;
        }
        const int character =
            event.character != 0 ? event.character : event.key;
        if (character >= 32 && character < 127) {
            char ch = static_cast<char>(character);
            if (state_edit.format == ValueFormat::Hex) {
                if (std::isxdigit(static_cast<unsigned char>(ch)) == 0) {
                    // A hex value editor only accepts hex digits; other
                    // printable keys are ignored rather than inserted.
                    return true;
                }
                ch = static_cast<char>(
                    std::toupper(static_cast<unsigned char>(ch)));
            }
            state_edit.buffer.insert(
                state_edit.buffer.begin() + state_edit.cursor, ch);
            ++state_edit.cursor;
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
                // One page is 64 bytes = four 16-byte rows at the fixed panel
                // height (the same step on every VM).
                memory_base = memory_base >= 64 ? memory_base - 64 : 0;
                scroll_state(SurfacePanel::Memory).offset = 0;
            } else {
                memory_base += 64;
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
    // A hover tooltip is anchored to the old geometry: hide it instead of
    // letting it hang off the resized window.
    impl_->tooltip_visible = false;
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
    // A load is a new program even when the path and PC look the same: drop the
    // decoded-window cache so the first frame after it decodes afresh.
    impl_->disasm_cache.valid = false;
    if (impl_->program.loaded) {
        // A load ends any Home/wizard state: the debugger now owns the screen.
        impl_->wizard = Impl::ProjectWizardState{};
    }
    // Recents are the host's store (recorded on the interactive load actions);
    // Home re-reads them the next time it is shown.
    impl_->home_dirty = true;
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

std::vector<std::string> DebuggerSurface::displayed_source_lines() const {
    return impl_->source_state.text;
}

bool DebuggerSurface::chooser_visible() const {
    return impl_->chooser_shown();
}

bool DebuggerSurface::home_visible() const {
    return impl_->chooser_shown();
}

std::string DebuggerSurface::home_message() const {
    return impl_->home_message;
}

std::string DebuggerSurface::chooser_message() const {
    return impl_->home_message;
}

std::vector<std::string> DebuggerSurface::home_rows() const {
    return impl_->home_row_text();
}

int DebuggerSurface::home_row_count() const {
    return static_cast<int>(impl_->home_rows_cache.size());
}

int DebuggerSurface::home_selected() const {
    return impl_->home_selected;
}

int DebuggerSurface::home_continue_index() const {
    return impl_->home_continue_index;
}

int DebuggerSurface::home_missing_count() const {
    return impl_->home_missing_count;
}

std::string DebuggerSurface::home_target() const {
    return impl_->home_target;
}

bool DebuggerSurface::home_target_locked() const {
    return impl_->home_target_locked_value();
}

std::vector<std::string> DebuggerSurface::home_target_rows() const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < impl_->home_targets_cache.size(); ++index) {
        const std::string& id = impl_->home_targets_cache[index];
        rows.push_back(std::string(id == impl_->home_target ? "(o) " : "( ) ") + id);
    }
    return rows;
}

std::vector<std::string> DebuggerSurface::home_example_rows() const {
    std::vector<std::string> rows;
    for (const TargetCatalogExample& example : impl_->home_examples_cache) {
        rows.push_back(example.label + "  " + impl_->home_examples_target);
    }
    return rows;
}

bool DebuggerSurface::home_examples_expanded() const {
    return impl_->home_examples_expanded;
}

bool DebuggerSurface::home_busy() const {
    return impl_->legacy_prompt.open || impl_->project_picker_open ||
           impl_->load_confirm.visible;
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
    default: return "SOURCES";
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
    if (index < 0 ||
        index >= static_cast<int>(impl_->wizard.targets.size())) {
        return false;
    }
    return impl_->wizard.target_cursor == index;
}

std::string DebuggerSurface::project_wizard_selected_target() const {
    return impl_->wizard_selected_target();
}

std::vector<std::string> DebuggerSurface::project_wizard_review() const {
    return impl_->wizard_review_lines();
}

std::string DebuggerSurface::project_wizard_project_file() const {
    return impl_->wizard_project_file_preview();
}

std::vector<WizardTextRow> DebuggerSurface::project_wizard_text_rows() const {
    std::vector<WizardTextRow> rows;
    if (!impl_->wizard.open) {
        return rows;
    }
    rows.reserve(impl_->wizard_frame.lines.size());
    for (const Impl::WizardLine& line : impl_->wizard_frame.lines) {
        const int line_h =
            Canvas::text_height(line.role) * std::max(1, line.scale);
        rows.push_back(WizardTextRow{
            Rect{line.x, line.y,
                 Canvas::text_width(line.text, line.role), line_h},
            line.text});
    }
    return rows;
}

bool DebuggerSurface::project_editor_visible() const {
    return impl_->editor.open;
}

int DebuggerSurface::project_editor_section() const {
    return impl_->editor.section;
}

std::string DebuggerSurface::project_editor_section_title() const {
    switch (impl_->editor.section) {
    case 0: return "PROJECT";
    case 1: return "SOURCES";
    case 2: return "RUNTIME & LIBRARIES";
    case 3: return "BOOT";
    default: return "BUILD";
    }
}

int DebuggerSurface::project_editor_scroll() const {
    return impl_->editor.scroll;
}

std::string DebuggerSurface::project_editor_root() const {
    return impl_->editor.location.root;
}

std::string DebuggerSurface::project_editor_name() const {
    return project::resolve_name(impl_->editor.draft,
                                 impl_->editor.location.root);
}

std::string DebuggerSurface::project_editor_target() const {
    return impl_->editor.draft.target;
}

bool DebuggerSurface::project_editor_multi_target() const {
    return impl_->editor.multi;
}

std::vector<std::string> DebuggerSurface::project_editor_profile_rows() const {
    std::vector<std::string> rows;
    if (!impl_->editor.multi) {
        return rows;
    }
    for (const std::string& id :
         project::target_profile_ids(impl_->editor.multi_draft)) {
        rows.push_back((id == impl_->editor.draft.target ? "(o) " : "( ) ") +
                       id);
    }
    return rows;
}

bool DebuggerSurface::project_editor_catalog_available() const {
    return impl_->editor.has_catalog;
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

std::string DebuggerSurface::project_editor_return_label() const {
    return impl_->editor_return_label();
}

std::vector<std::string> DebuggerSurface::project_editor_source_rows() const {
    return impl_->editor_source_rows();
}

int DebuggerSurface::project_editor_source_count() const {
    return static_cast<int>(impl_->editor.draft.sources.size());
}

std::vector<int> DebuggerSurface::project_editor_selected_sources() const {
    return std::vector<int>(impl_->editor.source_selected.begin(),
                            impl_->editor.source_selected.end());
}

std::vector<std::string>
DebuggerSurface::project_editor_external_source_rows() const {
    return impl_->editor_external_source_rows();
}

int DebuggerSurface::project_editor_external_source_count() const {
    return static_cast<int>(impl_->editor.draft.external.size());
}

bool DebuggerSurface::project_editor_external_prompt_visible() const {
    return impl_->editor.external_prompt.open;
}

std::string DebuggerSurface::project_editor_external_prompt_error() const {
    return impl_->editor.external_prompt.error;
}

std::vector<std::string> DebuggerSurface::project_editor_library_rows() const {
    return impl_->editor_library_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_boot_rows() const {
    return impl_->editor_boot_rows();
}

std::vector<std::string> DebuggerSurface::project_editor_custom_object_rows() const {
    return impl_->editor_custom_object_rows();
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

std::vector<ProjectBuildStatus>
DebuggerSurface::project_editor_build_results() const {
    return impl_->editor.build_results;
}

bool DebuggerSurface::project_editor_build_log_visible() const {
    return impl_->editor.build_log_open;
}

std::string DebuggerSurface::project_editor_build_log_text() const {
    return impl_->editor.build_log;
}

bool DebuggerSurface::project_editor_map_visible() const {
    return impl_->editor.open && impl_->editor.map.has_build;
}

int DebuggerSurface::project_editor_map_tab() const {
    return impl_->editor.map.tab;
}

std::string DebuggerSurface::project_editor_map_tab_title() const {
    return impl_->editor.map.tab == 1 && impl_->editor.map.kernel_present
               ? "KERNEL"
               : "PROGRAM";
}

std::vector<std::string> DebuggerSurface::project_editor_map_summary() const {
    return impl_->editor_map_lines();
}

std::string DebuggerSurface::project_editor_map_notice() const {
    return impl_->editor.map.notice;
}

bool DebuggerSurface::project_editor_full_map_visible() const {
    return impl_->editor.map.full_open;
}

std::string DebuggerSurface::project_editor_full_map_text() const {
    const bool kernel_tab = impl_->editor.map.tab == 1 &&
                            impl_->editor.map.kernel_present;
    return kernel_tab ? impl_->editor.map.kernel.raw
                      : impl_->editor.map.program.raw;
}

bool DebuggerSurface::project_editor_save_as_visible() const {
    return impl_->editor.save_as.open;
}

std::vector<std::string>
DebuggerSurface::project_editor_save_as_target_rows() const {
    return impl_->editor_save_as_target_rows();
}

std::string DebuggerSurface::project_editor_save_as_target() const {
    if (impl_->editor.save_as.targets.empty()) {
        return {};
    }
    const int cursor = std::clamp(
        impl_->editor.save_as.cursor, 0,
        static_cast<int>(impl_->editor.save_as.targets.size()) - 1);
    return impl_->editor.save_as.targets[static_cast<std::size_t>(cursor)];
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

bool DebuggerSurface::project_picker_visible() const {
    return impl_->project_picker_open;
}

bool DebuggerSurface::legacy_prompt_visible() const {
    return impl_->legacy_prompt.open;
}

std::string DebuggerSurface::legacy_prompt_file() const {
    return impl_->legacy_prompt.file;
}

std::vector<std::string> DebuggerSurface::legacy_prompt_target_rows() const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < impl_->legacy_prompt.targets.size();
         ++index) {
        const std::string& id = impl_->legacy_prompt.targets[index];
        rows.push_back(std::string(
                           static_cast<int>(index) == impl_->legacy_prompt.cursor
                               ? "(o) "
                               : "( ) ") +
                       id);
    }
    return rows;
}

std::string DebuggerSurface::legacy_prompt_target() const {
    if (impl_->legacy_prompt.targets.empty()) {
        return {};
    }
    const int cursor = std::clamp(
        impl_->legacy_prompt.cursor, 0,
        static_cast<int>(impl_->legacy_prompt.targets.size()) - 1);
    return impl_->legacy_prompt.targets[static_cast<std::size_t>(cursor)];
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
    // One-shot startup trigger: consume the latch on the first interactive tick
    // even when this is not a Home start (direct load, editor, wizard), or when
    // the setting is off or no compatible recent exists. No later tick -- in
    // particular returning to Home after a program was loaded and unloaded --
    // may auto-continue.
    const bool startup_tick = !impl_->auto_continue_attempted;
    impl_->auto_continue_attempted = true;
    if (impl_->editor.open) {
        return;
    }
    if (impl_->wizard.open) {
        return;
    }
    if (impl_->chooser_shown()) {
        // Recents are read from the host (no project parsing): refresh every
        // time Home is on screen so an action or another window's change shows
        // up, keeping the selected row by identity.
        impl_->refresh_home();
        if (startup_tick) {
            impl_->maybe_auto_continue_home();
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
    // True for either inline text editor: the Memory address field or a
    // register value being edited in the State panel.
    return impl_->editing || impl_->state_edit.active;
}

bool DebuggerSurface::inspector_open() const {
    return impl_->inspector_open;
}

bool DebuggerSurface::tooltip_visible() const {
    return impl_->tooltip_visible;
}

std::string DebuggerSurface::tooltip_text() const {
    return impl_->tooltip_visible ? impl_->tooltip_text : std::string();
}

std::vector<std::string> DebuggerSurface::tooltip_rows() const {
    return impl_->tooltip_visible ? impl_->tooltip_lines
                                  : std::vector<std::string>{};
}

Rect DebuggerSurface::tooltip_rect() const {
    return impl_->tooltip_visible ? impl_->tooltip_rect : Rect{};
}

bool DebuggerSurface::state_edit_active() const {
    return impl_->state_edit.active;
}

std::string DebuggerSurface::state_edit_value() const {
    return impl_->state_edit.active ? impl_->state_edit.buffer : std::string();
}

int DebuggerSurface::state_edit_cursor() const {
    return impl_->state_edit.active ? impl_->state_edit.cursor : 0;
}

std::vector<RegisterHit> DebuggerSurface::register_hits() const {
    impl_->update_scroll(SurfacePanel::State);
    const int offset = impl_->scroll_state(SurfacePanel::State).offset;
    std::vector<RegisterHit> hits;
    for (const auto& row : impl_->state_rows()) {
        if (row.kind != Impl::StateRow::Kind::Register) {
            continue;
        }
        RegisterHit hit;
        hit.group = row.group;
        hit.index = row.index;
        hit.label = row.label_text;
        hit.value = row.value_text;
        hit.label_rect = row.label_rect;
        hit.label_rect.y -= offset * row_height();
        hit.value_rect = row.value_rect;
        hit.value_rect.y -= offset * row_height();
        hit.writable = row.writable;
        hit.integer = state_integer_format(row.format);
        hits.push_back(std::move(hit));
    }
    return hits;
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

std::vector<std::string> DebuggerSurface::memory_dump_lines() const {
    return impl_->memory_lines();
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
