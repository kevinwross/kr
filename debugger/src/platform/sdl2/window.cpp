// The file picker runs zenity and kdialog with popen(), which POSIX declares in
// <stdio.h>. The tree builds with CMAKE_CXX_EXTENSIONS OFF (-std=c++20), whose
// __STRICT_ANSI__ hides the POSIX declarations unless a feature test macro asks
// for them; this file is Linux-only, so declaring the level is safe.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "krdbg/picker.h"
#include "krdbg/window.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <unistd.h>

#include "../multi_file_picker.h"
#include "../window_aspect.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

namespace krdbg::platform {
namespace {

// SDL_Init refcounts the video subsystem; SDL_Quit does not. Pairing each
// successful SDL_Init with SDL_QuitSubSystem keeps other windows (our video and
// display pop-outs, or a host that initialised SDL itself) alive until their
// own reference is released. Each window owns exactly one reference.
bool acquire_sdl_video(bool& held) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        return false;
    }
    held = true;
    return true;
}

void release_sdl_video(bool& held) {
    if (!held) {
        return;
    }
    held = false;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

int map_key(SDL_Keycode key) {
    switch (key) {
    case SDLK_ESCAPE: return key::Escape;
    case SDLK_TAB: return key::Tab;
    case SDLK_BACKSPACE: return key::Backspace;
    case SDLK_RETURN: return key::Enter;
    case SDLK_LEFT: return key::Left;
    case SDLK_RIGHT: return key::Right;
    case SDLK_UP: return key::Up;
    case SDLK_DOWN: return key::Down;
    case SDLK_HOME: return key::Home;
    case SDLK_END: return key::End;
    case SDLK_PAGEUP: return key::PageUp;
    case SDLK_PAGEDOWN: return key::PageDown;
    case SDLK_DELETE: return key::Delete;
    case SDLK_F1: return key::F1;
    case SDLK_F2: return key::F2;
    case SDLK_F3: return key::F3;
    case SDLK_F4: return key::F4;
    case SDLK_F5: return key::F5;
    case SDLK_F6: return key::F6;
    case SDLK_F7: return key::F7;
    case SDLK_F8: return key::F8;
    case SDLK_F9: return key::F9;
    case SDLK_F10: return key::F10;
    case SDLK_F11: return key::F11;
    case SDLK_F12: return key::F12;
    default: return 0;
    }
}

int first_codepoint(const char* text) {
    if (text == nullptr || text[0] == '\0') {
        return 0;
    }
    const auto lead = static_cast<unsigned char>(text[0]);
    if (lead < 0x80U) {
        return lead;
    }
    // The surface does not edit text; report the first UTF-8 code point so a
    // later COM panel receives the right value for Latin-1 input.
    if ((lead & 0xE0U) == 0xC0U && text[1] != '\0') {
        return ((lead & 0x1FU) << 6) | (static_cast<unsigned char>(text[1]) & 0x3FU);
    }
    return lead;
}

// The surface needs a letter's code point because it matches letter shortcuts
// (R, Ctrl-V) against the character, not the virtual key. SDL delivers plain
// letters through SDL_TEXTINPUT, but a Ctrl or Alt combination produces no text
// input, so recover the ASCII letter from the keycode for those events.
int modified_letter(SDL_Keycode keycode, Uint16 modifiers) {
    const bool chord = (modifiers & (KMOD_CTRL | KMOD_ALT)) != 0;
    if (!chord || keycode < 0x20 || keycode >= 0x7F) {
        return 0;
    }
    return static_cast<int>(keycode);
}

// Runs one fixed picker command and captures its complete output and exit code.
// False means the tool could not be started at all (popen failed); a tool that
// ran and was cancelled is true here with a non-zero exit code.
bool run_picker_output(const char* command, std::string& output,
                       int& exit_code) {
    FILE* pipe = ::popen(command, "r");
    if (pipe == nullptr) {
        return false;
    }
    std::string text;
    int character = 0;
    while ((character = std::fgetc(pipe)) != EOF) {
        text.push_back(static_cast<char>(character));
    }
    exit_code = ::pclose(pipe);
    output = std::move(text);
    return true;
}

// Runs one fixed picker command and reads the single path line it prints. The
// output interpretation (non-zero exit, empty line, missing program) is the
// shared picker_output_path() contract, so the file and folder pickers agree
// about cancellation and a test can exercise it without a display.
bool run_picker(const char* command, std::string& path) {
    std::string output;
    int exit_code = 0;
    if (!run_picker_output(command, output, exit_code)) {
        return false;
    }
    const std::size_t newline = output.find('\n');
    const std::string_view first_line =
        newline == std::string::npos
            ? std::string_view(output)
            : std::string_view(output).substr(0, newline);
    return picker_output_path(exit_code, first_line, path);
}

// True when `name` is an executable on PATH. The external zenity/kdialog path
// is preferred when a desktop tool is actually installed; the built-in browser
// below is the fallback when neither is.
bool executable_on_path(const char* name) {
    const char* path = std::getenv("PATH");
    if (path == nullptr) {
        return false;
    }
    std::string_view rest(path);
    while (!rest.empty()) {
        const std::size_t colon = rest.find(':');
        const std::string_view entry = rest.substr(0, colon);
        if (!entry.empty()) {
            const std::filesystem::path candidate =
                std::filesystem::path(entry) / name;
            if (::access(candidate.c_str(), X_OK) == 0) {
                return true;
            }
        }
        if (colon == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(colon + 1);
    }
    return false;
}

bool external_picker_available() {
    return executable_on_path("zenity") || executable_on_path("kdialog");
}

// The flat pattern list for the built-in browser's project picker fallback:
// the same rows zenity/kdialog and Win32 render, so the fallback shows only
// project files (the active model's v2 extension and Legacy, or all v2
// extensions without a known target).
std::vector<std::string> project_fallback_patterns(std::string_view target) {
    std::vector<std::string> patterns;
    for (const FileFilter& filter : project_file_filters(target)) {
        patterns.insert(patterns.end(), filter.patterns.begin(),
                        filter.patterns.end());
    }
    return patterns;
}

class SdlWindow;

SdlWindow* g_active_window = nullptr;

// Draws the built-in browser. The layout is fixed so the mouse mapping and the
// keyboard highlight share one set of constants.
constexpr int kPickerWidth = 960;
constexpr int kPickerHeight = 600;
constexpr int kPickerListTop = 106;
constexpr int kPickerRowHeight = 24;
constexpr int kPickerFooterHeight = 38;

int picker_rows() {
    return (kPickerHeight - kPickerListTop - kPickerFooterHeight) /
           kPickerRowHeight;
}

int picker_first(const PickerState& state) {
    const int rows = picker_rows();
    if (rows <= 0 || state.selected() < static_cast<std::size_t>(rows)) {
        return 0;
    }
    return static_cast<int>(state.selected()) - rows + 1;
}

void draw_picker(Canvas& canvas, const PickerState& state, bool directories_only,
                 int first) {
    const Color background{18, 18, 22};
    const Color header{28, 28, 34};
    const Color path_bar{24, 24, 29};
    const Color selection{48, 64, 96};
    const Color text{220, 220, 226};
    const Color dim{150, 152, 162};
    canvas.clear(background);
    canvas.fill(Rect{0, 0, canvas.width(), 58}, header);
    canvas.text(18, 10, directories_only ? "Choose a folder" : "Open a file",
                text, FontRole::UiBold);
    canvas.text(18, 32,
                directories_only
                    ? "Enter open   O choose this folder   Backspace parent   Esc cancel"
                    : "Enter open   Backspace parent   Esc cancel",
                dim, FontRole::Ui);
    canvas.fill(Rect{0, 58, canvas.width(), 34}, path_bar);
    std::string shown = state.directory().string();
    while (shown.size() > 4 &&
           Canvas::text_width(shown) > canvas.width() - 36) {
        shown.erase(0, 1);
    }
    canvas.text(18, 66, shown, text, FontRole::Mono);

    const int rows = picker_rows();
    const int start = first;
    const int stop = std::min(static_cast<int>(state.entries().size()),
                              start + rows);
    for (int index = start; index < stop; ++index) {
        const int y = kPickerListTop + (index - start) * kPickerRowHeight;
        const bool selected = static_cast<std::size_t>(index) == state.selected();
        if (selected) {
            canvas.fill(Rect{8, y - 3, canvas.width() - 16, kPickerRowHeight},
                        selection);
        }
        const PickerEntry& entry = state.entries()[static_cast<std::size_t>(index)];
        std::string name = entry.name;
        if (entry.directory) name += "/";
        canvas.text(24, y, name, selected ? text : dim, FontRole::Mono);
    }
    if (state.entries().empty()) {
        canvas.text(24, kPickerListTop, "(empty directory)", dim, FontRole::Mono);
    }
    const int footer_y = canvas.height() - 27;
    canvas.text(18, footer_y, "Esc cancel", dim, FontRole::Ui);
    if (!state.entries().empty()) {
        const std::string counter =
            std::to_string(state.selected() + 1) + "/" +
            std::to_string(state.entries().size());
        canvas.text(canvas.width() - Canvas::text_width(counter) - 20, footer_y,
                    counter, dim, FontRole::Ui);
    }
}

class SdlWindow final : public IWindow {
public:
    ~SdlWindow() override { destroy(); }

    bool create(std::string_view title, int width, int height) override;
    void destroy() override;
    [[nodiscard]] bool valid() const override { return window_ != nullptr; }

    bool poll(Event& event) override;
    void present(const Canvas& canvas) override;
    void set_title(std::string_view title) override;
    void invalidate() override {}

    // The built-in file/folder browser used when no desktop picker tool is
    // installed. Returns true only when the user chose a path. `patterns`
    // optionally limits the file rows (directories stay visible); empty shows
    // every file, which is what the existing pickers pass.
    bool pick_path(std::string& path, std::string_view initial_directory,
                   bool directories_only,
                   const std::vector<std::string>& patterns = {});

private:
    void recreate_texture(int width, int height);
    void map(const SDL_Event& source, Event& event) const;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int texture_width_ = 0;
    int texture_height_ = 0;
    bool sdl_video_ref_ = false;
};

bool SdlWindow::create(std::string_view title, int width, int height) {
    SDL_SetMainReady();
    if (!acquire_sdl_video(sdl_video_ref_)) {
        return false;
    }
    const std::string owned_title(title);
    window_ = SDL_CreateWindow(owned_title.c_str(), SDL_WINDOWPOS_CENTERED,
                               SDL_WINDOWPOS_CENTERED, width, height,
                               SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (window_ == nullptr) {
        destroy();
        return false;
    }
    SDL_SetWindowMinimumSize(window_, 800, 520);
    renderer_ = SDL_CreateRenderer(
        window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (renderer_ == nullptr) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (renderer_ == nullptr) {
        destroy();
        return false;
    }
    recreate_texture(width, height);
    if (texture_ == nullptr) {
        destroy();
        return false;
    }
    g_active_window = this;
    return true;
}

void SdlWindow::recreate_texture(int width, int height) {
    if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888,
                                 SDL_TEXTUREACCESS_STREAMING, width, height);
    texture_width_ = width;
    texture_height_ = height;
}

void SdlWindow::destroy() {
    if (g_active_window == this) {
        g_active_window = nullptr;
    }
    if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
    if (renderer_ != nullptr) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    release_sdl_video(sdl_video_ref_);
}

bool SdlWindow::poll(Event& event) {
    SDL_Event source{};
    while (SDL_PollEvent(&source) != 0) {
        if (source.type == SDL_QUIT) {
            event = Event{};
            event.kind = Event::Kind::Quit;
            return true;
        }
        Event mapped;
        map(source, mapped);
        if (mapped.kind != Event::Kind::None) {
            event = mapped;
            return true;
        }
    }
    return false;
}

void SdlWindow::map(const SDL_Event& source, Event& event) const {
    event = Event{};
    switch (source.type) {
    case SDL_WINDOWEVENT:
        if (source.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
            source.window.event == SDL_WINDOWEVENT_RESIZED) {
            event.kind = Event::Kind::Resize;
            event.width = source.window.data1;
            event.height = source.window.data2;
        }
        break;
    case SDL_KEYDOWN:
        event.kind = Event::Kind::KeyDown;
        event.key = map_key(source.key.keysym.sym);
        event.shift = (source.key.keysym.mod & KMOD_SHIFT) != 0;
        event.control = (source.key.keysym.mod & KMOD_CTRL) != 0;
        event.alt = (source.key.keysym.mod & KMOD_ALT) != 0;
        if (event.key == 0) {
            event.character = modified_letter(source.key.keysym.sym,
                                              source.key.keysym.mod);
            if (event.character == 0) {
                event.kind = Event::Kind::None;
            }
        }
        break;
    case SDL_KEYUP:
        event.kind = Event::Kind::KeyUp;
        event.key = map_key(source.key.keysym.sym);
        event.shift = (source.key.keysym.mod & KMOD_SHIFT) != 0;
        event.control = (source.key.keysym.mod & KMOD_CTRL) != 0;
        event.alt = (source.key.keysym.mod & KMOD_ALT) != 0;
        if (event.key == 0) {
            event.kind = Event::Kind::None;
        }
        break;
    case SDL_TEXTINPUT:
        event.kind = Event::Kind::KeyDown;
        event.character = first_codepoint(source.text.text);
        if (event.character == 0) {
            event.kind = Event::Kind::None;
        }
        break;
    case SDL_MOUSEMOTION:
        event.kind = Event::Kind::MouseMove;
        event.x = source.motion.x;
        event.y = source.motion.y;
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        event.kind = source.type == SDL_MOUSEBUTTONDOWN ? Event::Kind::MouseDown
                                                        : Event::Kind::MouseUp;
        event.x = source.button.x;
        event.y = source.button.y;
        event.button = source.button.button == SDL_BUTTON_LEFT
                           ? 0
                           : (source.button.button == SDL_BUTTON_RIGHT ? 1 : 2);
        break;
    case SDL_MOUSEWHEEL:
        event.kind = Event::Kind::Wheel;
        event.x = source.wheel.mouseX;
        event.y = source.wheel.mouseY;
        event.wheel = source.wheel.y;
        break;
    default:
        break;
    }
}

void SdlWindow::present(const Canvas& canvas) {
    if (canvas.width() != texture_width_ || canvas.height() != texture_height_) {
        recreate_texture(canvas.width(), canvas.height());
    }
    if (texture_ == nullptr) {
        return;
    }
    SDL_UpdateTexture(texture_, nullptr, canvas.pixels().data(),
                      canvas.width() * static_cast<int>(sizeof(std::uint32_t)));
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);
}

bool SdlWindow::pick_path(std::string& path, std::string_view initial_directory,
                          bool directories_only,
                          const std::vector<std::string>& patterns) {
    if (window_ == nullptr || renderer_ == nullptr) {
        return false;
    }
    PickerState state;
    if (!state.open(std::string(initial_directory), directories_only,
                    patterns)) {
        return false;
    }
    Canvas canvas(kPickerWidth, kPickerHeight);
    std::string chosen;
    int last_click_index = -1;
    std::uint32_t last_click_time = 0;
    for (;;) {
        const int first = picker_first(state);
        draw_picker(canvas, state, directories_only, first);
        present(canvas);
        bool handled = false;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            handled = true;
            switch (event.type) {
            case SDL_QUIT:
                return false;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                    return false;
                }
                break;
            case SDL_KEYDOWN: {
                const SDL_Keycode key = event.key.keysym.sym;
                if (key == SDLK_ESCAPE) {
                    return false;
                }
                if (key == SDLK_UP) {
                    state.move(-1);
                } else if (key == SDLK_DOWN) {
                    state.move(1);
                } else if (key == SDLK_PAGEUP) {
                    state.page(-picker_rows());
                } else if (key == SDLK_PAGEDOWN) {
                    state.page(picker_rows());
                } else if (key == SDLK_HOME) {
                    state.begin();
                } else if (key == SDLK_END) {
                    state.end();
                } else if (key == SDLK_BACKSPACE || key == SDLK_LEFT) {
                    (void)state.parent();
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    const PickAction action = state.activate(chosen);
                    if (action == PickAction::Chosen) {
                        path = chosen;
                        return true;
                    }
                } else if (directories_only &&
                           (key == SDLK_o || key == SDLK_SPACE)) {
                    if (state.choose_directory(chosen)) {
                        path = chosen;
                        return true;
                    }
                }
                break;
            }
            case SDL_MOUSEWHEEL:
                state.move(-event.wheel.y);
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (event.button.button != SDL_BUTTON_LEFT) {
                    break;
                }
                {
                    int output_width = 0;
                    int output_height = 0;
                    SDL_GetWindowSize(window_, &output_width, &output_height);
                    if (output_width <= 0 || output_height <= 0) {
                        break;
                    }
                    const int canvas_y =
                        event.button.y * canvas.height() / output_height;
                    if (canvas_y < kPickerListTop) {
                        break;
                    }
                    const int row = (canvas_y - kPickerListTop) / kPickerRowHeight;
                    if (row < 0 || row >= picker_rows()) {
                        break;
                    }
                    const std::size_t index =
                        static_cast<std::size_t>(first + row);
                    if (index >= state.entries().size()) {
                        break;
                    }
                    const bool same =
                        index == static_cast<std::size_t>(last_click_index);
                    state.select(index);
                    const std::uint32_t now = SDL_GetTicks();
                    if (same && now - last_click_time < 400) {
                        const PickAction action = state.activate(chosen);
                        if (action == PickAction::Chosen) {
                            path = chosen;
                            return true;
                        }
                        last_click_index = -1;
                    } else {
                        last_click_index = static_cast<int>(index);
                        last_click_time = now;
                    }
                }
                break;
            default:
                break;
            }
        }
        if (!handled) {
            SDL_Delay(8);
        }
    }
}

void SdlWindow::set_title(std::string_view title) {
    if (window_ != nullptr) {
        SDL_SetWindowTitle(window_, std::string(title).c_str());
    }
}

class SdlVideoWindow final : public IVideoWindow {
public:
    ~SdlVideoWindow() override { destroy(); }

    bool create(std::string_view title, int width, int height) override {
        if (!acquire_sdl_video(sdl_video_ref_)) {
            return false;
        }
        window_ = SDL_CreateWindow(std::string(title).c_str(),
                                   SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, width, height,
                                   SDL_WINDOW_RESIZABLE);
        if (window_ == nullptr) {
            release_sdl_video(sdl_video_ref_);
            return false;
        }
        SDL_SetWindowMinimumSize(window_, 160, 120);
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
        if (renderer_ == nullptr) {
            renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        }
        if (renderer_ == nullptr) {
            destroy();
            return false;
        }
        window_id_ = SDL_GetWindowID(window_);
        return true;
    }

    void destroy() override {
        if (texture_ != nullptr) {
            SDL_DestroyTexture(texture_);
            texture_ = nullptr;
        }
        if (renderer_ != nullptr) {
            SDL_DestroyRenderer(renderer_);
            renderer_ = nullptr;
        }
        if (window_ != nullptr) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
        }
        window_id_ = 0;
        release_sdl_video(sdl_video_ref_);
    }

    [[nodiscard]] bool valid() const override { return window_ != nullptr; }

    bool poll(Event& event) override {
        SDL_Event raw{};
        while (SDL_PollEvent(&raw) != 0) {
            if (raw.type == SDL_QUIT) {
                event = Event{};
                event.kind = Event::Kind::Quit;
                return true;
            }
            if (raw.type == SDL_WINDOWEVENT && raw.window.windowID == window_id_ &&
                raw.window.event == SDL_WINDOWEVENT_CLOSE) {
                event = Event{};
                event.kind = Event::Kind::Quit;
                return true;
            }
            if (raw.type == SDL_WINDOWEVENT && raw.window.windowID == window_id_ &&
                (raw.window.event == SDL_WINDOWEVENT_RESIZED ||
                 raw.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
                // SDL2 has no aspect-ratio API, so the resize is corrected here
                // after the fact. The guard keeps our own SDL_SetWindowSize from
                // re-entering the correction, and the retained texture is
                // re-presented so a resize does not show an empty backbuffer.
                if (!resizing_) {
                    enforce_aspect();
                }
                render_last();
                int width = 0;
                int height = 0;
                SDL_GetWindowSize(window_, &width, &height);
                event = Event{};
                event.kind = Event::Kind::Resize;
                event.width = width;
                event.height = height;
                return true;
            }
            if (window_ == nullptr || SDL_GetKeyboardFocus() != window_) {
                continue;
            }
            if (raw.type == SDL_TEXTINPUT) {
                // Letters reach the guest/shortcut path as code points; see
                // modified_letter() for the chorded keys that produce no text.
                const int character = first_codepoint(raw.text.text);
                if (character == 0) {
                    continue;
                }
                event = Event{};
                event.kind = Event::Kind::KeyDown;
                event.character = character;
                return true;
            }
            if (raw.type == SDL_KEYDOWN) {
                event = Event{};
                event.kind = Event::Kind::KeyDown;
                event.key = map_key(raw.key.keysym.sym);
                event.shift = (raw.key.keysym.mod & KMOD_SHIFT) != 0;
                event.control = (raw.key.keysym.mod & KMOD_CTRL) != 0;
                event.alt = (raw.key.keysym.mod & KMOD_ALT) != 0;
                if (event.key == 0) {
                    event.character = modified_letter(raw.key.keysym.sym,
                                                      raw.key.keysym.mod);
                    if (event.character == 0) {
                        continue;
                    }
                }
                return true;
            }
        }
        return false;
    }

    void present(const FramebufferView& frame, bool fit) override {
        if (renderer_ == nullptr || frame.width <= 0 || frame.height <= 0) {
            return;
        }
        const bool same_frame =
            texture_ != nullptr && frame.frame_number != 0 &&
            frame.frame_number == last_frame_number_ &&
            frame_width_ == frame.width && frame_height_ == frame.height &&
            fit_ == fit;
        if (same_frame) {
            // The surface already gates the DISPLAY pop-out; this keeps the VIDEO
            // pop-out from re-uploading an unchanged committed frame every tick.
            return;
        }
        if (texture_ == nullptr || texture_width_ != frame.width ||
            texture_height_ != frame.height) {
            if (texture_ != nullptr) {
                SDL_DestroyTexture(texture_);
            }
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING, frame.width,
                                         frame.height);
            texture_width_ = frame.width;
            texture_height_ = frame.height;
        }
        if (texture_ == nullptr) {
            return;
        }
        SDL_UpdateTexture(texture_, nullptr, frame.pixels.data(), frame.stride);
        frame_width_ = frame.width;
        frame_height_ = frame.height;
        fit_ = fit;
        last_frame_number_ = frame.frame_number;
        render_last();
    }

    void set_title(std::string_view title) override {
        if (window_ != nullptr) {
            SDL_SetWindowTitle(window_, std::string(title).c_str());
        }
    }

    void resize_client(int width, int height) override {
        if (window_ == nullptr || width <= 0 || height <= 0) {
            return;
        }
        SDL_SetWindowSize(window_, width, height);
        render_last();
    }

    void set_resize_unit(int width, int height) override {
        resize_unit_width_ = std::max(0, width);
        resize_unit_height_ = std::max(0, height);
    }

    void set_resizable(bool resizable) override {
        if (window_ != nullptr) {
            SDL_SetWindowResizable(window_, resizable ? SDL_TRUE : SDL_FALSE);
        }
    }

    void set_aspect_locked(bool locked) override { aspect_locked_ = locked; }

private:
    // Keeps the pop-out client at the presented frame's aspect. The window size
    // includes no border in SDL, so the client size is the window size.
    void enforce_aspect() {
        if (window_ == nullptr || frame_width_ <= 0 || frame_height_ <= 0) {
            return;
        }
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(window_, &width, &height);
        const double aspect = static_cast<double>(frame_width_) /
                              static_cast<double>(frame_height_);
        const ClientSize locked =
            aspect_locked_ ? lock_client_aspect(width, height, aspect)
                           : ClientSize{width, height};
        const ClientSize snapped =
            resize_unit_width_ > 0 && resize_unit_height_ > 0
                ? snap_client_to_cells(locked, resize_unit_width_,
                                       resize_unit_height_)
                : snap_client_to_whole_frames(locked, frame_width_, frame_height_);
        if (snapped.width == width && snapped.height == height) {
            return;
        }
        resizing_ = true;
        SDL_SetWindowSize(window_, snapped.width, snapped.height);
        resizing_ = false;
    }

    // Draws the retained texture at the current output size. Called after a
    // present and after a resize so the pop-out is never blank between frames.
    void render_last() {
        if (renderer_ == nullptr || texture_ == nullptr || frame_width_ <= 0 ||
            frame_height_ <= 0) {
            return;
        }
        int output_width = 0;
        int output_height = 0;
        SDL_GetRendererOutputSize(renderer_, &output_width, &output_height);
        SDL_Rect destination{0, 0, frame_width_, frame_height_};
        if (fit_) {
            const double scale = std::min(
                static_cast<double>(output_width) / frame_width_,
                static_cast<double>(output_height) / frame_height_);
            destination.w = std::max(1, static_cast<int>(frame_width_ * scale));
            destination.h = std::max(1, static_cast<int>(frame_height_ * scale));
            destination.x = (output_width - destination.w) / 2;
            destination.y = (output_height - destination.h) / 2;
        }
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        SDL_RenderCopy(renderer_, texture_, nullptr, &destination);
        SDL_RenderPresent(renderer_);
    }

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    std::uint32_t window_id_ = 0;
    int texture_width_ = 0;
    int texture_height_ = 0;
    int frame_width_ = 0;
    int frame_height_ = 0;
    int resize_unit_width_ = 0;
    int resize_unit_height_ = 0;
    bool aspect_locked_ = true;
    bool fit_ = true;
    bool resizing_ = false;
    std::uint64_t last_frame_number_ = 0;
    bool sdl_video_ref_ = false;
};

} // namespace

std::unique_ptr<IWindow> create_window() {
    return std::make_unique<SdlWindow>();
}

std::unique_ptr<IVideoWindow> create_video_window() {
    return std::make_unique<SdlVideoWindow>();
}

bool open_file_dialog(std::string& path, std::string_view initial_directory,
                      std::string_view target) {
    // No desktop picker tool: use the in-process browser instead of reporting
    // that the host has no picker. The browser is also what makes cancellation
    // distinguishable from an unavailable service (see has_file_picker()).
    if (!external_picker_available()) {
        return g_active_window != nullptr &&
               g_active_window->pick_path(path, initial_directory, false);
    }
    // LOAD's picker on Linux. The commands are fixed literals (see
    // file_picker_commands()): no user data reaches the shell, and each picker
    // runs only if the previous one produced no path. A cancelled dialog and a
    // missing program are the same answer, "the user chose nothing", so the
    // caller keeps the current image. Both tools open on the target-aware
    // images-and-sources row; the picker tools have no portable
    // initial-directory argument, so it is not forwarded here (the demo still
    // opens at the project root on Win32).
    (void)initial_directory;
    for (const std::string& command : file_picker_commands(target)) {
        if (run_picker(command.c_str(), path)) {
            return true;
        }
    }
    return false;
}

bool open_files_dialog(std::string_view initial_directory,
                       std::string_view target,
                       std::vector<std::string>& paths, std::string& error) {
    error.clear();
    if (!external_picker_available()) {
        // No desktop tool: the in-process browser is the fallback, as for
        // open_file_dialog(). It has no multi-selection mode, so it returns at
        // most the one file the user activates. No active window means the host
        // has no picker at all: a refusal with an empty error, like the null
        // presenter, with has_file_picker() false.
        std::string path;
        if (g_active_window == nullptr ||
            !g_active_window->pick_path(path, initial_directory, false)) {
            return false;
        }
        paths.clear();
        paths.push_back(std::move(path));
        return true;
    }
    // ADD FILES' multi-select picker on Linux: zenity first, kdialog second,
    // each with the multi-selection flags and one path per output line (see
    // multi_file_picker_commands()). The initial directory is forwarded by both
    // tools. A dialog that runs and is cancelled, or prints no path, leaves
    // `paths` untouched with an empty error, like open_file_dialog(); the next
    // tool is still tried when the first produced nothing. If neither command
    // could be launched at all the service failed rather than the user
    // cancelling, so `error` receives a diagnostic (has_file_picker() is true).
    bool started = false;
    std::vector<std::string> chosen;
    for (const std::string& command :
         multi_file_picker_commands(initial_directory, target)) {
        std::string output;
        int exit_code = 0;
        if (!run_picker_output(command.c_str(), output, exit_code)) {
            continue;
        }
        started = true;
        if (multi_picker_output_paths(exit_code, output, chosen)) {
            paths = std::move(chosen);
            return true;
        }
    }
    if (!started) {
        error = "could not run the file picker (zenity or kdialog)";
    }
    return false;
}

bool open_folder_dialog(std::string& path, std::string_view initial_directory) {
    if (!external_picker_available()) {
        return g_active_window != nullptr &&
               g_active_window->pick_path(path, initial_directory, true);
    }
    // OPEN PROJECT's picker on Linux: zenity first, kdialog second, exactly one
    // fixed command per tool with the initial directory single-quoted by
    // folder_picker_commands(). A cancelled dialog and a missing program are the
    // same answer, "the user chose nothing", so the caller keeps the current
    // project and the path is left untouched.
    for (const std::string& command :
         folder_picker_commands(initial_directory)) {
        if (run_picker(command.c_str(), path)) {
            return true;
        }
    }
    return false;
}

bool open_project_file_dialog(std::string& path,
                              std::string_view initial_directory,
                              std::string_view target) {
    if (!external_picker_available()) {
        // No desktop picker tool: the in-process browser, as for
        // open_file_dialog(), with its file rows limited to the same project
        // filter patterns zenity/kdialog and Win32 render. No active window
        // means the host has no picker at all (has_file_picker() is false); a
        // cancelled browser leaves `path` untouched.
        return g_active_window != nullptr &&
               g_active_window->pick_path(path, initial_directory, false,
                                          project_fallback_patterns(target));
    }
    // OPEN PROJECT on Linux: zenity first, kdialog second, with the separate
    // project filter rows and the project directory forwarded as the start
    // directory (see project_file_picker_commands()). A cancelled dialog and a
    // missing program are the same answer, "the user chose nothing", so the
    // caller keeps the current project and `path` is left untouched.
    for (const std::string& command :
         project_file_picker_commands(initial_directory, target)) {
        if (run_picker(command.c_str(), path)) {
            return true;
        }
    }
    return false;
}

bool has_file_picker() {
    return g_active_window != nullptr || external_picker_available();
}

bool has_folder_picker() {
    return g_active_window != nullptr || external_picker_available();
}

std::filesystem::path executable_directory() {
    std::error_code error;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) {
        return {};
    }
    return self.parent_path();
}

std::string clipboard_text() {
    char* text = SDL_GetClipboardText();
    if (text == nullptr) {
        return {};
    }
    std::string result(text);
    SDL_free(text);
    return result;
}

bool set_clipboard_text(std::string_view text) {
    return SDL_SetClipboardText(std::string(text).c_str()) == 0;
}

} // namespace krdbg::platform
