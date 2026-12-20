#pragma once

#include <cstdint>
#include <memory>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/canvas.h"
#include "krdbg/target.h"

namespace krdbg::platform {

// Key codes are platform-neutral and match the values used by the KR16 and KR32
// presenters, so a future host can forward keys between windows unchanged.
namespace key {
inline constexpr int Escape = 256;
inline constexpr int Tab = 257;
inline constexpr int Backspace = 258;
inline constexpr int Enter = 259;
inline constexpr int Left = 260;
inline constexpr int Right = 261;
inline constexpr int Up = 262;
inline constexpr int Down = 263;
inline constexpr int Home = 264;
inline constexpr int End = 265;
inline constexpr int PageUp = 266;
inline constexpr int PageDown = 267;
inline constexpr int Delete = 268;
inline constexpr int F1 = 269;
inline constexpr int F2 = 270;
inline constexpr int F3 = 271;
inline constexpr int F4 = 272;
inline constexpr int F5 = 273;
inline constexpr int F6 = 274;
inline constexpr int F7 = 275;
inline constexpr int F8 = 276;
inline constexpr int F9 = 277;
inline constexpr int F10 = 278;
inline constexpr int F11 = 279;
inline constexpr int F12 = 280;
} // namespace key

struct Event {
    enum class Kind {
        None, Quit, Resize, KeyDown, KeyUp, MouseDown, MouseUp, MouseMove, Wheel
    };

    Kind kind = Kind::None;
    int key = 0;        // namespace key for KeyDown/KeyUp
    int character = 0;  // Unicode code point for KeyDown; 0 when none
    int button = 0;     // 0 left, 1 right, 2 middle
    bool shift = false;
    bool control = false;
    bool alt = false;
    int x = 0;
    int y = 0;
    int wheel = 0;      // detents; positive is away from the user
    int width = 0;      // Resize
    int height = 0;     // Resize
};

// One top-level window. A presenter blits the completed Canvas and maps host
// input to Event; it owns no surface state. The platform library linked at
// build time supplies create_window(), the file/folder pickers and
// clipboard_text().
class IWindow {
public:
    virtual ~IWindow() = default;

    virtual bool create(std::string_view title, int width, int height) = 0;
    virtual void destroy() = 0;
    [[nodiscard]] virtual bool valid() const = 0;

    // Returns false when no event is pending. Quit is reported once.
    virtual bool poll(Event& event) = 0;
    virtual void present(const Canvas& canvas) = 0;
    virtual void set_title(std::string_view title) = 0;
    virtual void invalidate() = 0;
};

// A separate top-level window that presents the guest framebuffer at native
// size or aspect-preserving fit. The surface owns it and forwards function keys.
class IVideoWindow {
public:
    virtual ~IVideoWindow() = default;
    // width and height are the client area, not the outer window size.
    virtual bool create(std::string_view title, int width, int height) = 0;
    virtual void destroy() = 0;
    [[nodiscard]] virtual bool valid() const = 0;
    virtual bool poll(Event& event) = 0;
    virtual void present(const FramebufferView& frame, bool fit) = 0;
    // Resizes the client area while keeping the platform's frame decoration.
    // The surface uses this when a guest grid change updates the natural size.
    virtual void resize_client(int /*width*/, int /*height*/) {}
    // Sets the manual-resize step. Text-display pop-outs pass one character
    // cell; a zero pair keeps the default whole-frame snapping (video pop-outs).
    virtual void set_resize_unit(int /*width*/, int /*height*/) {}
    // Locks or unlocks the window's user-resize affordance. A guest-locked
    // DISPLAY grid disables it.
    virtual void set_resizable(bool /*resizable*/) {}
    // Keeps a user resize aspect-locked. The unlocked DISPLAY pop-out turns
    // this off so the right and bottom edges can change columns and rows
    // independently; video pop-outs keep it on.
    virtual void set_aspect_locked(bool /*locked*/) {}
    virtual void set_title(std::string_view title) = 0;
};

// The platform factory. Exactly one platform implementation is linked.
[[nodiscard]] std::unique_ptr<IWindow> create_window();
[[nodiscard]] std::unique_ptr<IVideoWindow> create_video_window();

// M0 stubs: the host wires the picker and the clipboard when LOAD and the COM
// panel land (M5 and M2).
// Opens the native picker, starting in `initial_directory` when it is not empty.
// `target` is the active VM id ("kr32", "kr216", "kr232", ...). The default
// filter accepts that model's image extension plus C/C++/assembly sources, so a
// source file or its built image can be chosen without changing filters; the
// image-only, source-only, project, all-machine-image and all-files filters
// remain available (see krdbg/file_filters.h). A cancelled dialog is a refusal,
// not an error: the function returns false and leaves `path` untouched.
bool open_file_dialog(std::string& path, std::string_view initial_directory = {},
                      std::string_view target = {});

// Opens the native multi-select picker for ADD FILES and the New Project
// wizard's source step, starting in `initial_directory` when it is not empty.
// `target` is the active VM id ("kr32", "kr216", "kr232", ...). The picker's
// default (and only source) filter accepts that model's source extensions
// (C/C++/assembly, the catalog's source_extensions) with an all-files fallback
// row; it is the source-oriented companion of open_file_dialog(), whose
// image/project rows and behaviour are unchanged.
//
// On success returns true and replaces `paths` with one or more chosen files in
// picker order; `error` is cleared.
//
// On every false return `paths` is left untouched and `error` is cleared. A
// cancelled dialog is a refusal, not an error: returns false with an empty
// `error`. A host with no picker at all (the null presenter, or SDL2 with no
// window and neither zenity nor kdialog) also returns false with an empty
// `error`; check has_file_picker() to tell that unavailable service apart from
// cancellation, exactly as for open_file_dialog(). A non-empty `error` is set
// only when the picker exists (has_file_picker() is true) but could not be
// opened or could not return its selection.
//
// The SDL2 host's in-process fallback browser has no multi-selection mode:
// when neither zenity nor kdialog is installed it returns the single file the
// user picks (or false for cancellation). The external zenity/kdialog path
// returns every selected path, one path per line.
bool open_files_dialog(std::string_view initial_directory,
                       std::string_view target,
                       std::vector<std::string>& paths, std::string& error);

// Opens the native single-select picker for OPEN PROJECT (Home and the
// debugger's project picker), starting in `initial_directory` when it is not
// empty. It selects an existing project *file*, never a folder. `target` is the
// active VM id ("kr32", "kr216", "kr232", ...): a known target's default filter
// row accepts only that model's v2 project extension (`kr232 projects`:
// `*.kr232proj`), with a separate `Legacy projects` row (`*.krproj`) for the
// v1 migration prompt; an empty or unknown target opens on all v2 project
// extensions with no model preferred, keeping Legacy separate (see
// krdbg/file_filters.h and krdbg/picker.h). The chosen path is handed to the
// host's project opener, which validates the document and its target.
//
// The cancellation and unavailable-service contract is open_file_dialog()'s: a
// cancelled dialog, or a host with no picker at all (the null presenter, or
// SDL2 with no window and neither zenity nor kdialog), returns false and leaves
// `path` untouched; check has_file_picker() to tell the unavailable service
// apart from cancellation. The SDL2 host uses the same in-process fallback
// browser as open_file_dialog() when neither zenity nor kdialog is installed,
// with its file rows limited to the shared project filter patterns.
bool open_project_file_dialog(std::string& path,
                              std::string_view initial_directory = {},
                              std::string_view target = {});

// Selects a directory through the native folder picker (the New Project
// wizard's Choose Folder step and the editor's Add Folder / Save As flows; Open
// Project uses open_project_file_dialog() above). `initial_directory` seeds the
// picker when non-empty; a platform that cannot express it starts at the
// picker's own default. The cancellation contract is the file picker's: a
// cancelled dialog, or a host with no picker at all (the null presenter),
// returns false and leaves `path` untouched. The picker only selects existing
// directories; creating the folder for NEW PROJECT is the wizard's step, not
// the picker's.
bool open_folder_dialog(std::string& path,
                        std::string_view initial_directory = {});

// Whether the host can present the picker at all. A false `open_*_dialog()`
// result is a cancellation on a host that has a picker, and an unavailable
// service only on one that does not. The SDL2 host has a built-in fallback when
// neither zenity nor kdialog is installed; the Win32 and null hosts are fixed.
[[nodiscard]] bool has_file_picker();
[[nodiscard]] bool has_folder_picker();

// The directory holding the running executable; empty when the platform cannot
// report it. Used to find the toolchain and the project root beside the binary.
[[nodiscard]] std::filesystem::path executable_directory();
std::string clipboard_text();
// Replaces the host clipboard with UTF-8 text. Returns false when the platform
// cannot provide a clipboard; a read-only text view may then only display text.
bool set_clipboard_text(std::string_view text);

} // namespace krdbg::platform
