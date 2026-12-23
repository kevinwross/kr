#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if defined(KRC_TEST_PRESENTER_SDL2)
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "window_internal.h"
#endif

#include "doctest.h"
#include "krcm/display/display_abi.h"
#include "krcm/display/text_display.h"
#include "krcm/presenter/content.h"
#include "krcm/presenter/event.h"
#include "krcm/presenter/frame.h"
#include "krcm/presenter/presenter.h"
#include "krcm/presenter/text_window.h"
#include "krcm/presenter/window.h"

namespace {

using krcm::display::TextDisplay;
using krcm::presenter::Backend;
using krcm::presenter::Content;
using krcm::presenter::EmbeddedGlyphSource;
using krcm::presenter::Event;
using krcm::presenter::EventType;
using krcm::presenter::FrameAccessor;
using krcm::presenter::FrameView;
using krcm::presenter::Key;
using krcm::presenter::MouseButton;
using krcm::presenter::Presenter;
using krcm::presenter::PresenterConfig;
using krcm::presenter::TextDiff;
using krcm::presenter::TextSnapshot;
using krcm::presenter::RunOptions;

constexpr std::uint32_t kWhite = 0xFFFFFFFFu;
constexpr std::uint32_t kBlack = 0xFF000000u;
constexpr std::uint32_t kBlue = 0xFF0000FFu;

[[nodiscard]] std::filesystem::path unique_screenshot_path(std::string_view stem) {
    // The unit binary can run as the whole-suite row and as the presenter-only row
    // at the same time, so the name carries the clock and a per-process address.
    static std::uint64_t counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto address = reinterpret_cast<std::uintptr_t>(&counter);
    const std::string name =
        std::string(stem) + "-" + std::to_string(static_cast<long long>(stamp)) + "-" +
        std::to_string(static_cast<unsigned long long>(address)) + "-" +
        std::to_string(++counter) + ".ppm";
    // The preprocessor tests' convention: the current directory is the build tree
    // under ctest and is writable, so the test never depends on a system temp dir.
    return std::filesystem::current_path() / name;
}

[[nodiscard]] std::vector<char> read_bytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE_MESSAGE(file.good(), "cannot open " << path.string());
    return std::vector<char>(std::istreambuf_iterator<char>(file),
                             std::istreambuf_iterator<char>());
}

[[nodiscard]] std::string read_text(const std::filesystem::path& path) {
    const std::vector<char> bytes = read_bytes(path);
    return std::string(bytes.begin(), bytes.end());
}

// A committed frame the test owns, with an optional commit counter.
class MemoryFrame final : public FrameAccessor {
public:
    MemoryFrame(std::uint32_t width, std::uint32_t height)
        : width_(width), height_(height), pixels_(static_cast<std::size_t>(width) * height) {}

    [[nodiscard]] std::uint32_t frame_width() const noexcept override { return width_; }
    [[nodiscard]] std::uint32_t frame_height() const noexcept override { return height_; }
    [[nodiscard]] std::uint32_t frame_stride() const noexcept override { return width_; }
    [[nodiscard]] const std::uint32_t* frame_pixels() const noexcept override {
        return pixels_.data();
    }
    [[nodiscard]] std::uint64_t frame_number() const noexcept override { return number; }

    void set(std::size_t index, std::uint32_t value) { pixels_[index] = value; }
    std::uint64_t number = 0;

private:
    std::uint32_t width_;
    std::uint32_t height_;
    std::vector<std::uint32_t> pixels_;
};

// Splits a binary PPM's header from its pixels and checks the header is P6.
struct Ppm {
    std::size_t header_bytes = 0;
    int width = 0;
    int height = 0;
    int maxval = 0;
    bool well_formed = false;
};

[[nodiscard]] Ppm parse_ppm(const std::vector<char>& bytes) {
    Ppm ppm;
    std::size_t newlines = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        if (bytes[index] == '\n') {
            ++newlines;
            // "P6\n<width> <height>\n255\n": three newlines, then raw pixels.
            if (newlines == 3) {
                ppm.header_bytes = index + 1;
                break;
            }
        }
    }
    if (ppm.header_bytes == 0) return ppm;
    const std::string header(bytes.begin(),
                             bytes.begin() + static_cast<std::ptrdiff_t>(ppm.header_bytes));
    const std::string magic = header.substr(0, 2);
    if (magic != "P6") return ppm;
    int width = 0;
    int height = 0;
    int maxval = 0;
    for (std::size_t index = 2; index < header.size();) {
        if (header[index] == '#') {
            while (index < header.size() && header[index] != '\n') ++index;
            continue;
        }
        if (header[index] < '0' || header[index] > '9') {
            ++index;
            continue;
        }
        int value = 0;
        while (index < header.size() && header[index] >= '0' && header[index] <= '9') {
            value = value * 10 + (header[index] - '0');
            ++index;
        }
        if (width == 0) {
            width = value;
        } else if (height == 0) {
            height = value;
        } else {
            maxval = value;
        }
    }
    if (width <= 0 || height <= 0 || maxval != 255) return ppm;
    ppm.width = width;
    ppm.height = height;
    ppm.maxval = maxval;
    ppm.well_formed = true;
    return ppm;
}

}  // namespace

TEST_CASE("presenter: win32 virtual keys map to neutral keys") {
    CHECK(krcm::presenter::key_from_win32_virtual(0x08) == Key::Backspace);
    CHECK(krcm::presenter::key_from_win32_virtual(0x09) == Key::Tab);
    CHECK(krcm::presenter::key_from_win32_virtual(0x0D) == Key::Enter);
    CHECK(krcm::presenter::key_from_win32_virtual(0x1B) == Key::Escape);
    CHECK(krcm::presenter::key_from_win32_virtual(0x25) == Key::Left);
    CHECK(krcm::presenter::key_from_win32_virtual(0x26) == Key::Up);
    CHECK(krcm::presenter::key_from_win32_virtual(0x27) == Key::Right);
    CHECK(krcm::presenter::key_from_win32_virtual(0x28) == Key::Down);
    CHECK(krcm::presenter::key_from_win32_virtual(0x24) == Key::Home);
    CHECK(krcm::presenter::key_from_win32_virtual(0x23) == Key::End);
    CHECK(krcm::presenter::key_from_win32_virtual(0x21) == Key::PageUp);
    CHECK(krcm::presenter::key_from_win32_virtual(0x22) == Key::PageDown);
    CHECK(krcm::presenter::key_from_win32_virtual(0x2D) == Key::Insert);
    CHECK(krcm::presenter::key_from_win32_virtual(0x2E) == Key::Delete);
    CHECK(krcm::presenter::key_from_win32_virtual(0x70) == Key::F1);
    CHECK(krcm::presenter::key_from_win32_virtual(0x7B) == Key::F12);
    // Printable keys arrive as text input; an unknown virtual key maps to nothing.
    CHECK(krcm::presenter::key_from_win32_virtual(0x41) == Key::None);
    CHECK(krcm::presenter::key_from_win32_virtual(0x30) == Key::None);
    CHECK(krcm::presenter::key_from_win32_virtual(0x00) == Key::None);
}

TEST_CASE("presenter: SDL2 keycodes map to the same neutral keys") {
    CHECK(krcm::presenter::key_from_sdl_keycode(8) == Key::Backspace);
    CHECK(krcm::presenter::key_from_sdl_keycode(9) == Key::Tab);
    CHECK(krcm::presenter::key_from_sdl_keycode(13) == Key::Enter);
    CHECK(krcm::presenter::key_from_sdl_keycode(27) == Key::Escape);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000050) == Key::Left);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000052) == Key::Up);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004F) == Key::Right);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000051) == Key::Down);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004A) == Key::Home);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004D) == Key::End);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004B) == Key::PageUp);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004E) == Key::PageDown);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000049) == Key::Insert);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000004C) == Key::Delete);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x4000003A) == Key::F1);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000045) == Key::F12);
    CHECK(krcm::presenter::key_from_sdl_keycode('a') == Key::None);
    CHECK(krcm::presenter::key_from_sdl_keycode(0x40000000) == Key::None);

    CHECK(krcm::presenter::key_name(Key::Escape) == "escape");
    CHECK(krcm::presenter::key_name(Key::PageDown) == "page-down");
    Event event;
    CHECK_FALSE(event.is_key());
    event.type = EventType::KeyDown;
    CHECK(event.is_key());
}

TEST_CASE("presenter: neutral keys carry the display ABI codes that exist") {
    // Left and Right are the display ABI's own values, so a VM forwards them
    // without a second table.
    CHECK(Key::Left == static_cast<Key>(krcm::display::kKeyLeft));
    CHECK(Key::Right == static_cast<Key>(krcm::display::kKeyRight));
    CHECK(krcm::presenter::display_key_code(Key::Backspace) == krcm::display::kKeyBackspace);
    CHECK(krcm::presenter::display_key_code(Key::Tab) == krcm::display::kKeyTab);
    CHECK(krcm::presenter::display_key_code(Key::Enter) == krcm::display::kKeyEnter);
    CHECK(krcm::presenter::display_key_code(Key::Escape) == krcm::display::kKeyEscape);
    CHECK(krcm::presenter::display_key_code(Key::Left) == krcm::display::kKeyLeft);
    CHECK(krcm::presenter::display_key_code(Key::Right) == krcm::display::kKeyRight);
    // The ABI has no code for the other keys, so a caller keeps them local.
    CHECK(krcm::presenter::display_key_code(Key::Up) == 0);
    CHECK(krcm::presenter::display_key_code(Key::F1) == 0);
    CHECK(krcm::presenter::display_button_mask(MouseButton::Left) ==
          krcm::display::kButtonLeft);
    CHECK(krcm::presenter::display_button_mask(MouseButton::Right) ==
          krcm::display::kButtonRight);
    CHECK(krcm::presenter::display_button_mask(MouseButton::Middle) ==
          krcm::display::kButtonMiddle);
    CHECK(krcm::presenter::display_button_mask(MouseButton::None) == 0);
}

TEST_CASE("presenter: fit preserves the aspect and centres the image") {
    using krcm::presenter::fit_rect;
    using krcm::presenter::Rect;

    const Rect exact = fit_rect(640, 480, 800, 600);
    CHECK(exact.x == 0);
    CHECK(exact.y == 0);
    CHECK(exact.width == 800);
    CHECK(exact.height == 600);

    // 640x480 into 1000x400 is height-limited: 400 * 640/480 = 533.33 -> 533.
    const Rect wide = fit_rect(640, 480, 1000, 400);
    CHECK(wide.width == 533);
    CHECK(wide.height == 400);
    CHECK(wide.x == 233);  // (1000 - 533) / 2
    CHECK(wide.y == 0);

    // 100x100 into 50x100 is width-limited and centred vertically.
    const Rect narrow = fit_rect(100, 100, 50, 100);
    CHECK(narrow.width == 50);
    CHECK(narrow.height == 50);
    CHECK(narrow.x == 0);
    CHECK(narrow.y == 25);

    // 3x2 into a 10x10 box scales by 10/3 and rounds the height to 7.
    const Rect rounded = fit_rect(3, 2, 10, 10);
    CHECK(rounded.width == 10);
    CHECK(rounded.height == 7);
    CHECK(rounded.x == 0);
    CHECK(rounded.y == 1);

    CHECK(fit_rect(0, 10, 10, 10).empty());
    CHECK(fit_rect(10, 10, 0, 10).empty());
    CHECK(fit_rect(10, 10, 10, -1).empty());
}

TEST_CASE("presenter: fit selects letterbox or a full-client stretch") {
    using krcm::presenter::present_rect;
    using krcm::presenter::Rect;

    // fit=true keeps the aspect-preserving letterbox.
    const Rect letterboxed = present_rect(640, 480, 1000, 400, true);
    CHECK(letterboxed.x == 233);
    CHECK(letterboxed.y == 0);
    CHECK(letterboxed.width == 533);
    CHECK(letterboxed.height == 400);

    // fit=false uses the whole client rectangle: the image is stretched, not centred.
    const Rect stretched = present_rect(640, 480, 1000, 400, false);
    CHECK(stretched.x == 0);
    CHECK(stretched.y == 0);
    CHECK(stretched.width == 1000);
    CHECK(stretched.height == 400);

    // Invalid inputs stay empty under either setting.
    CHECK(present_rect(0, 10, 10, 10, false).empty());
    CHECK(present_rect(10, 10, 0, 10, false).empty());
    CHECK(present_rect(10, 10, 10, -1, true).empty());
}

TEST_CASE("presenter: fit=false stretches text and hit-tests the stretched image") {
    TextDisplay display(30, 80, kWhite, kBlack);
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = 130;
    config.window.width = 640;
    config.window.height = 480;
    config.window.fit = false;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));
    REQUIRE(presenter.pump());

    // The 800x630 text image is stretched into 640x480: pixel (44, 39) maps to
    // image (55, 51), the centre of cell row 2 / column 5. Under the fit=true
    // letterbox (x offset 15, width 610) the same pixel would be column 3.
    std::uint16_t row = 0;
    std::uint16_t column = 0;
    CHECK(presenter.text_cell_at(44, 39, 80, 30, row, column));
    CHECK(row == 2);
    CHECK(column == 5);
    // x=2 is in the letterbox region under fit=true, but on the stretched image here.
    CHECK(presenter.text_cell_at(2, 39, 80, 30, row, column));
    CHECK(row == 2);
    CHECK(column == 0);
}

TEST_CASE("presenter: the text diff repaints only changed cells") {
    TextDisplay display(4, 4, kWhite, kBlack);
    const TextSnapshot empty = krcm::presenter::snapshot_text(display);
    REQUIRE(empty.valid());
    CHECK(empty.cells.size() == 16);
    CHECK(empty.cursor_visible);

    const TextDiff unchanged = krcm::presenter::diff_text(empty, empty);
    CHECK_FALSE(unchanged.changed);
    CHECK_FALSE(unchanged.geometry_changed);
    CHECK_FALSE(unchanged.cursor_changed);
    CHECK(unchanged.cells.empty());

    // One cell changes while the cursor returns to where it was: one repaint.
    display.set_cursor(2, 2);
    display.put('B');
    display.set_cursor(0, 0);
    const TextSnapshot one_cell = krcm::presenter::snapshot_text(display);
    const TextDiff changed = krcm::presenter::diff_text(empty, one_cell);
    CHECK(changed.changed);
    CHECK_FALSE(changed.geometry_changed);
    CHECK_FALSE(changed.cursor_changed);
    REQUIRE(changed.cells.size() == 1);
    CHECK(changed.cells[0] == 2 * 4 + 2);

    // A visible cursor move repaints the old cell and the new one.
    TextDisplay cursor_display(4, 4, kWhite, kBlack);
    const TextSnapshot cursor_home = krcm::presenter::snapshot_text(cursor_display);
    cursor_display.set_cursor(1, 1);
    const TextDiff moved =
        krcm::presenter::diff_text(cursor_home, krcm::presenter::snapshot_text(cursor_display));
    CHECK(moved.changed);
    CHECK(moved.cursor_changed);
    REQUIRE(moved.cells.size() == 2);
    CHECK(moved.cells[0] == 0);
    CHECK(moved.cells[1] == 1 * 4 + 1);

    // Hiding the cursor repaints the block it occupied.
    const TextSnapshot cursor_visible_at_1_1 =
        krcm::presenter::snapshot_text(cursor_display);
    cursor_display.set_cursor_visible(false);
    const TextDiff hidden =
        krcm::presenter::diff_text(cursor_visible_at_1_1, cursor_display);
    CHECK(hidden.changed);
    CHECK(hidden.cursor_changed);
    REQUIRE(hidden.cells.size() == 1);
    CHECK(hidden.cells[0] == 1 * 4 + 1);

    // A hidden cursor moving is not a repaint.
    TextDisplay hidden_display(4, 4, kWhite, kBlack);
    hidden_display.set_cursor_visible(false);
    const TextSnapshot hidden_snapshot = krcm::presenter::snapshot_text(hidden_display);
    hidden_display.set_cursor(3, 3);
    const TextDiff hidden_move =
        krcm::presenter::diff_text(hidden_snapshot, hidden_display);
    CHECK_FALSE(hidden_move.changed);
    CHECK(hidden_move.cursor_changed);
    CHECK(hidden_move.cells.empty());

    // Geometry change asks for a full repaint and no cell list.
    TextDisplay larger(5, 5, kWhite, kBlack);
    const TextDiff geometry =
        krcm::presenter::diff_text(empty, krcm::presenter::snapshot_text(larger));
    CHECK(geometry.changed);
    CHECK(geometry.geometry_changed);
    CHECK(geometry.cells.empty());
}

TEST_CASE("presenter: the frame gate presents only committed frames") {
    MemoryFrame frame(2, 2);
    frame.set(0, 0x00112233u);

    PresenterConfig config;
    config.backend = Backend::Null;
    config.show_cursor = false;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    CHECK(presenter.backend() == Backend::Null);

    presenter.set_content(Content::of_frame(frame));
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 1);
    CHECK(presenter.stats().frame_changes == 1);
    CHECK(presenter.presentation_width() == 2);
    CHECK(presenter.presentation_height() == 2);
    const std::uint64_t first_hash = presenter.presentation_hash();
    CHECK(first_hash != 0);

    // The commit counter and the pixels are unchanged: no second present.
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 1);

    // A frame that reports no counter is gated by its content hash.
    frame.set(1, 0x00445566u);
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 2);
    CHECK(presenter.presentation_hash() != first_hash);

    // With a real commit counter, the counter alone is authoritative.
    frame.number = 7;
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 3);
    frame.set(2, 0x00667788u);
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 3);
    frame.number = 8;
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 4);
}

TEST_CASE("presenter: a headless run presents and screenshots deterministically") {
    TextDisplay display(2, 3, kWhite, kBlack);
    display.put_string("Hi");
    display.set_cursor(1, 0);

    PresenterConfig config;
    config.backend = Backend::Null;
    // Geometry and PPM determinism are pinned at the native cell; the font-scale
    // rows below cover the shipped 130% default.
    config.font_scale = 100;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    CHECK(presenter.window_width() == 640);
    CHECK(presenter.window_height() == 480);
    CHECK_FALSE(presenter.screenshot_ppm(unique_screenshot_path("empty").string()));

    presenter.set_content(Content::of_text(display));
    CHECK(presenter.run(RunOptions{1, 0}) == 1);
    CHECK(presenter.stats().presents == 1);
    CHECK(presenter.stats().full_repaints == 1);
    CHECK(presenter.presentation_width() == 3 * EmbeddedGlyphSource::kCellWidth);
    CHECK(presenter.presentation_height() == 2 * EmbeddedGlyphSource::kCellHeight);
    const std::uint64_t hash = presenter.presentation_hash();

    const std::filesystem::path first = unique_screenshot_path("presenter-screenshot");
    const std::filesystem::path second = unique_screenshot_path("presenter-screenshot");
    REQUIRE(presenter.screenshot_ppm(first.string()));
    REQUIRE(presenter.screenshot_ppm(second.string()));
    const std::vector<char> bytes = read_bytes(first);
    CHECK(bytes == read_bytes(second));
    const Ppm ppm = parse_ppm(bytes);
    REQUIRE(ppm.well_formed);
    CHECK(ppm.width == 24);
    CHECK(ppm.height == 32);
    CHECK(bytes.size() - ppm.header_bytes ==
          static_cast<std::size_t>(ppm.width) * static_cast<std::size_t>(ppm.height) * 3u);

    // The scene's white text on black background: both colours are present.
    std::size_t white = 0;
    std::size_t black = 0;
    for (std::size_t offset = ppm.header_bytes; offset + 2 < bytes.size(); offset += 3) {
        const auto red = static_cast<unsigned char>(bytes[offset]);
        const auto green = static_cast<unsigned char>(bytes[offset + 1]);
        const auto blue = static_cast<unsigned char>(bytes[offset + 2]);
        if (red == 0xFF && green == 0xFF && blue == 0xFF) ++white;
        if (red == 0 && green == 0 && blue == 0) ++black;
    }
    CHECK(white > 0);
    CHECK(black > 0);

    // No content changed, so a second pump presents nothing and keeps the hash.
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 1);
    CHECK(presenter.presentation_hash() == hash);

    std::filesystem::remove(first);
    std::filesystem::remove(second);
}

TEST_CASE("presenter: the display font scale is the debugger default and range") {
    // The standalone presenter matches the krdbg DISPLAY terminal: 130% by default
    // and the same 50-200% range (gaps.md G-214).
    CHECK(krcm::presenter::kDefaultFontScale == 130);
    CHECK(krcm::presenter::kMinFontScale == 50);
    CHECK(krcm::presenter::kMaxFontScale == 200);
    PresenterConfig config;
    config.backend = Backend::Null;
    CHECK(config.font_scale == 130);

    Presenter presenter(config);
    REQUIRE(presenter.valid());
    CHECK(presenter.font_scale() == 130);
    CHECK(presenter.text_cell_width() == 10);   // 8 * 130% = 10.4 -> 10
    CHECK(presenter.text_cell_height() == 21);  // 16 * 130% = 20.8 -> 21

    // The metric helper is the one place the rounding rule lives.
    using krcm::presenter::text_cell_metrics;
    using krcm::presenter::TextCellMetrics;
    CHECK(text_cell_metrics(krcm::presenter::embedded_glyphs(), 100) ==
          TextCellMetrics{8, 16});
    CHECK(text_cell_metrics(krcm::presenter::embedded_glyphs(), 125) ==
          TextCellMetrics{10, 20});
    CHECK(text_cell_metrics(krcm::presenter::embedded_glyphs(), 200) ==
          TextCellMetrics{16, 32});

    presenter.set_font_scale(100);
    CHECK(presenter.font_scale() == 100);
    CHECK(presenter.text_cell_width() == 8);
    CHECK(presenter.text_cell_height() == 16);
    presenter.set_font_scale(150);
    CHECK(presenter.text_cell_width() == 12);
    CHECK(presenter.text_cell_height() == 24);
    // Out-of-range values clamp instead of refusing: the CLI validates and names
    // a bad value, the package never renders a zero-size cell.
    presenter.set_font_scale(10);
    CHECK(presenter.font_scale() == krcm::presenter::kMinFontScale);
    CHECK(presenter.text_cell_width() == 4);
    CHECK(presenter.text_cell_height() == 8);
    presenter.set_font_scale(500);
    CHECK(presenter.font_scale() == krcm::presenter::kMaxFontScale);
    CHECK(presenter.text_cell_width() == 16);
    CHECK(presenter.text_cell_height() == 32);
}

TEST_CASE("presenter: the font scale sizes the composed text image") {
    TextDisplay display(2, 3, kWhite, kBlack);
    display.put_string("Hi");

    const auto render = [&display](int scale, std::uint32_t& width,
                                   std::uint32_t& height, std::uint64_t& hash) {
        PresenterConfig config;
        config.backend = Backend::Null;
        config.font_scale = scale;
        Presenter presenter(config);
        REQUIRE(presenter.valid());
        presenter.set_content(Content::of_text(display));
        REQUIRE(presenter.pump());
        width = presenter.presentation_width();
        height = presenter.presentation_height();
        hash = presenter.presentation_hash();
    };

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t native_hash = 0;
    render(100, width, height, native_hash);
    CHECK(width == 3 * 8);
    CHECK(height == 2 * 16);

    std::uint64_t doubled_hash = 0;
    render(200, width, height, doubled_hash);
    CHECK(width == 3 * 16);
    CHECK(height == 2 * 32);
    CHECK(doubled_hash != native_hash);

    std::uint64_t default_hash = 0;
    render(krcm::presenter::kDefaultFontScale, width, height, default_hash);
    CHECK(width == 3 * 10);
    CHECK(height == 2 * 21);
    CHECK(default_hash != native_hash);

    // The image is deterministic: the same cells at the same scale hash the same,
    // and a screenshot reports the scaled native size.
    std::uint64_t replay_hash = 0;
    render(krcm::presenter::kDefaultFontScale, width, height, replay_hash);
    CHECK(replay_hash == default_hash);
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = krcm::presenter::kDefaultFontScale;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));
    REQUIRE(presenter.pump());
    const std::filesystem::path path = unique_screenshot_path("presenter-scaled");
    REQUIRE(presenter.screenshot_ppm(path.string()));
    const Ppm ppm = parse_ppm(read_bytes(path));
    REQUIRE(ppm.well_formed);
    CHECK(ppm.width == 3 * 10);
    CHECK(ppm.height == 2 * 21);
    std::filesystem::remove(path);
}

TEST_CASE("presenter: a text frame refused by the scaled-image limit is counted and retried") {
    // 30 x 410 at the default 130% font scale: the native 3280x480 image passes the
    // Surface limits, but the scaled 4100x630 image exceeds FrameView::kMaxDimension.
    TextDisplay display(30, 410, kWhite, kBlack);
    PresenterConfig config;
    config.backend = Backend::Null;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));

    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 0);
    CHECK(presenter.stats().dropped_text_frames == 1);
    CHECK(presenter.presentation_width() == 0);

    // The refused snapshot was not committed, so the next pump retries the frame
    // instead of taking the unchanged-diff early return.
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 0);
    CHECK(presenter.stats().dropped_text_frames == 2);

    // A geometry that fits presents; the dropped count records the refused attempts.
    REQUIRE(display.set_grid(30, 80, false));
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 1);
    CHECK(presenter.stats().dropped_text_frames == 2);
    CHECK(presenter.presentation_width() == 80 * 10);
    CHECK(presenter.presentation_height() == 30 * 21);
}

TEST_CASE("presenter: a text frame the surface mode limit refuses is counted and retried") {
    // At the native cell, 30 x 600 composes 4800x480: wider than Surface's 4096 limit.
    TextDisplay display(30, 600, kWhite, kBlack);
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = 100;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));

    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 0);
    CHECK(presenter.stats().dropped_text_frames == 1);
    CHECK(presenter.stats().full_repaints == 0);

    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 0);
    CHECK(presenter.stats().dropped_text_frames == 2);
    CHECK(presenter.stats().full_repaints == 0);

    REQUIRE(display.set_grid(30, 80, false));
    CHECK(presenter.pump());
    CHECK(presenter.stats().presents == 1);
    CHECK(presenter.stats().dropped_text_frames == 2);
    CHECK(presenter.stats().full_repaints == 1);
    CHECK(presenter.presentation_width() == 80 * 8);
    CHECK(presenter.presentation_height() == 30 * 16);
}

TEST_CASE("presenter: text input is one printable BMP code point on both backends") {
    using krcm::presenter::text_codepoint_from_utf8;
    using krcm::presenter::text_codepoint_from_win32;

    // SDL2 UTF-8: ASCII, a two-byte and a three-byte code point decode whole.
    CHECK(text_codepoint_from_utf8("A") == 0x41u);
    CHECK(text_codepoint_from_utf8("\xC3\xA9") == 0xE9u);        // e-acute
    CHECK(text_codepoint_from_utf8("\xE4\xB8\xAD") == 0x4E2Du);  // CJK U+4E2D
    // Non-BMP (four-byte) input is dropped whole, never returned as its lead byte.
    CHECK(text_codepoint_from_utf8("\xF0\x9F\x98\x80") == 0u);
    // A surrogate code point, a lone continuation, an invalid lead, a truncated
    // sequence, a control code and an empty payload are all dropped explicitly.
    CHECK(text_codepoint_from_utf8("\xED\xA0\x80") == 0u);
    CHECK(text_codepoint_from_utf8("\x80") == 0u);
    CHECK(text_codepoint_from_utf8("\xFF") == 0u);
    CHECK(text_codepoint_from_utf8("\xC3") == 0u);
    CHECK(text_codepoint_from_utf8("\x01") == 0u);
    CHECK(text_codepoint_from_utf8("") == 0u);

    // Win32 WM_CHAR: a printable BMP code unit passes; a control code, a surrogate
    // half (a non-BMP character arrives as two) and an above-BMP unit are dropped.
    CHECK(text_codepoint_from_win32('A') == 0x41u);
    CHECK(text_codepoint_from_win32(0x4E2Du) == 0x4E2Du);
    CHECK(text_codepoint_from_win32(0x1Fu) == 0u);
    CHECK(text_codepoint_from_win32(0xD800u) == 0u);
    CHECK(text_codepoint_from_win32(0xDFFFu) == 0u);
    CHECK(text_codepoint_from_win32(0xFFFFu) == 0u);
}

TEST_CASE("presenter: a text window resizes in cells and maps client pixels") {
    TextDisplay display(30, 80, kWhite, kBlack);
    display.put_string("Hello");
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = krcm::presenter::kDefaultFontScale;
    config.window.width = 800;
    config.window.height = 630;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));
    REQUIRE(presenter.pump());
    CHECK(presenter.window_width() == 800);
    CHECK(presenter.window_height() == 630);

    // A client pixel maps through the aspect fit to the displayed cell. The image
    // fills the window here, so the arithmetic is one cell division.
    std::uint16_t row = 0;
    std::uint16_t column = 0;
    CHECK(presenter.text_cell_at(5 * 10 + 4, 2 * 21 + 10, 80, 30, row, column));
    CHECK(row == 2);
    CHECK(column == 5);
    CHECK_FALSE(presenter.text_cell_at(-1, 0, 80, 30, row, column));
    CHECK_FALSE(presenter.text_cell_at(800, 0, 80, 30, row, column));

    // A window smaller than the image letterboxes it; the fit is still applied.
    presenter.resize_client(400, 315);
    CHECK(presenter.window_width() == 400);
    CHECK(presenter.window_height() == 315);
    CHECK(presenter.text_cell_at(26, 26, 80, 30, row, column));
    CHECK(row == 2);
    CHECK(column == 5);

    // The whole-cell grid a drag asks for rounds to the nearest cell and refuses a
    // geometry the display itself would refuse.
    std::uint16_t rows = 0;
    std::uint16_t columns = 0;
    CHECK(krcm::presenter::text_grid_for_client_size(1005, 500, 10, 21, rows, columns));
    CHECK(rows == 24);
    CHECK(columns == 101);
    CHECK(krcm::presenter::text_grid_for_client_size(10, 21, 10, 21, rows, columns));
    CHECK(rows == 1);
    CHECK(columns == 1);
    CHECK_FALSE(krcm::presenter::text_grid_for_client_size(0, 500, 10, 21, rows, columns));
    CHECK_FALSE(
        krcm::presenter::text_grid_for_client_size(1000000, 500, 10, 21, rows, columns));

    // The resize policy calls reach the backend; the null window records the size
    // and a locked grid's snap-back is the same call.
    presenter.set_resize_unit(10, 21);
    presenter.set_resizable(false);
    presenter.resize_client(1010, 504);
    CHECK(presenter.window_width() == 1010);
    CHECK(presenter.window_height() == 504);
    presenter.set_resizable(true);
}

TEST_CASE("presenter: the text-window policy resizes the grid in whole cells") {
    TextDisplay display(30, 80, kWhite, kBlack);
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = 100;
    config.window.width = 640;
    config.window.height = 480;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));
    krcm::presenter::TextWindowPolicy policy(presenter, display);
    policy.set_text(true);
    policy.apply();
    CHECK(presenter.window_width() == 80 * 8);
    CHECK(presenter.window_height() == 30 * 16);

    // An unlocked drag is a host grid request: each axis rounds to the nearest
    // cell, the grid changes, and the window snaps to the whole-cell size.
    Event resize;
    resize.type = EventType::Resize;
    resize.width = 1005;  // 1005 / 8 = 125.6 -> 126 columns
    resize.height = 500;  // 500 / 16 = 31.25 -> 31 rows
    policy.on_resize(resize);
    CHECK(display.cols() == 126);
    CHECK(display.rows() == 31);
    policy.apply();
    CHECK(presenter.window_width() == 126 * 8);
    CHECK(presenter.window_height() == 31 * 16);

    // A guest-locked grid owns its geometry: the drag is refused and the window
    // snaps back to the locked natural size.
    REQUIRE(display.set_grid(20, 40, true));
    policy.apply();
    CHECK(presenter.window_width() == 40 * 8);
    CHECK(presenter.window_height() == 20 * 16);
    Event locked_resize;
    locked_resize.type = EventType::Resize;
    locked_resize.width = 700;
    locked_resize.height = 500;
    policy.on_resize(locked_resize);
    policy.apply();
    CHECK(display.cols() == 40);
    CHECK(display.rows() == 20);
    CHECK(presenter.window_width() == 40 * 8);
    CHECK(presenter.window_height() == 20 * 16);

    // A guest set_grid() while the window is open moves the window to the new
    // natural size rather than stretching the new grid into the old client.
    REQUIRE(display.set_grid(40, 100, false));
    policy.apply();
    CHECK(presenter.window_width() == 100 * 8);
    CHECK(presenter.window_height() == 40 * 16);

    // Frame content releases the text policy: the platform keeps its free resize
    // and the presenter letterboxes the frame.
    policy.set_text(false);
    policy.apply();
    CHECK(presenter.window_width() == 100 * 8);
    CHECK(presenter.window_height() == 40 * 16);
}

TEST_CASE("presenter: a font-scale change refreshes the text-window resize unit") {
    TextDisplay display(30, 80, kWhite, kBlack);
    PresenterConfig config;
    config.backend = Backend::Null;
    config.font_scale = 100;
    Presenter presenter(config);
    REQUIRE(presenter.valid());
    presenter.set_content(Content::of_text(display));
    krcm::presenter::TextWindowPolicy policy(presenter, display);
    policy.set_text(true);
    policy.apply();
    CHECK(presenter.resize_unit_width() == 8);
    CHECK(presenter.resize_unit_height() == 16);
    CHECK(presenter.window_width() == 80 * 8);
    CHECK(presenter.window_height() == 30 * 16);

    // The runtime font scale changes the cell metrics, so apply() must refresh the
    // drag step as well as snapping to the new natural size.
    presenter.set_font_scale(150);
    policy.apply();
    CHECK(presenter.resize_unit_width() == 12);
    CHECK(presenter.resize_unit_height() == 24);
    CHECK(presenter.window_width() == 80 * 12);
    CHECK(presenter.window_height() == 30 * 24);

    presenter.set_font_scale(130);
    policy.apply();
    CHECK(presenter.resize_unit_width() == 10);
    CHECK(presenter.resize_unit_height() == 21);
    CHECK(presenter.window_width() == 80 * 10);
    CHECK(presenter.window_height() == 30 * 21);
}

TEST_CASE("presenter: run and post_event drive the loop without a window") {
    PresenterConfig config;
    config.backend = Backend::Null;
    Presenter presenter(config);
    REQUIRE(presenter.valid());

    // An idle presenter stops at the idle limit rather than spinning forever.
    CHECK(presenter.run(RunOptions{0, 2}) == 2);
    CHECK(presenter.stats().pumps == 2);

    Presenter second(config);
    REQUIRE(second.valid());
    Event key;
    key.type = EventType::KeyDown;
    key.key = Key::Enter;
    second.post_event(key);
    CHECK(second.pump());
    Event delivered;
    REQUIRE(second.poll_event(delivered));
    CHECK(delivered.type == EventType::KeyDown);
    CHECK(delivered.key == Key::Enter);
    CHECK_FALSE(second.poll_event(delivered));

    Event quit;
    quit.type = EventType::Quit;
    second.post_event(quit);
    CHECK_FALSE(second.pump());
    CHECK_FALSE(second.pump());
    CHECK(second.run() == 0);
}

TEST_CASE("presenter: an unbuilt backend and an invalid size are rejected") {
    const Backend other =
        krcm::presenter::compiled_backend() == Backend::Win32 ? Backend::Sdl2 : Backend::Win32;
    if (!krcm::presenter::backend_available(other)) {
        PresenterConfig config;
        config.backend = other;
        CHECK_THROWS_AS(Presenter{config}, std::invalid_argument);
    }
    PresenterConfig zero;
    zero.backend = Backend::Null;
    zero.window.width = 0;
    CHECK_THROWS_AS(Presenter{zero}, std::invalid_argument);
}

TEST_CASE("presenter: the embedded font is the shipped JetBrains Mono asset") {
    CHECK(EmbeddedGlyphSource::kCellWidth == 8);
    CHECK(EmbeddedGlyphSource::kCellHeight == 16);
    CHECK(EmbeddedGlyphSource::kFirstCode == 32);
    CHECK(EmbeddedGlyphSource::kLastCode == 126);
    CHECK(krcm::presenter::embedded_glyphs().cell_width() == 8);
    CHECK(EmbeddedGlyphSource::font_name() == "JetBrains Mono Regular");
    CHECK(EmbeddedGlyphSource::font_licence() == "SIL Open Font License 1.1");
    CHECK(EmbeddedGlyphSource::font_copyright().find("JetBrains Mono Project Authors") !=
          std::string_view::npos);

    const std::uint8_t* space = EmbeddedGlyphSource::glyph_bitmap(' ');
    REQUIRE(space != nullptr);
    std::size_t space_ink = 0;
    for (std::size_t index = 0; index < 8 * 16; ++index) {
        if (space[index] != 0) ++space_ink;
    }
    CHECK(space_ink == 0);

    const std::uint8_t* letter = EmbeddedGlyphSource::glyph_bitmap('A');
    REQUIRE(letter != nullptr);
    std::size_t letter_ink = 0;
    for (std::size_t index = 0; index < 8 * 16; ++index) {
        if (letter[index] != 0) ++letter_ink;
    }
    CHECK(letter_ink > 0);
    CHECK(EmbeddedGlyphSource::glyph_bitmap(0) == nullptr);
    CHECK(EmbeddedGlyphSource::glyph_bitmap(200) == nullptr);

    const std::filesystem::path root = KRC_SOURCE_DIR;
    for (const char* relative : {
             "src/presenter/fonts/JetBrainsMono-Regular-Subset.ttf",
             "src/presenter/fonts/OFL-JetBrainsMono.txt",
             "src/presenter/fonts/README.md",
             "src/presenter/fonts/embed_glyphs.py",
             "src/presenter/glyphs.h",
             "src/presenter/glyphs.cpp",
         }) {
        CAPTURE(relative);
        CHECK(std::filesystem::exists(root / relative));
    }
    const std::string licence =
        read_text(root / "src/presenter/fonts/OFL-JetBrainsMono.txt");
    CHECK(licence.find("SIL OPEN FONT LICENSE Version 1.1") != std::string::npos);
    CHECK(licence.find("JetBrains Mono") != std::string::npos);
    const std::string provenance = read_text(root / "src/presenter/fonts/README.md");
    CHECK(provenance.find("JetBrainsMono-Regular-Subset.ttf") != std::string::npos);
    CHECK(provenance.find("OFL-JetBrainsMono.txt") != std::string::npos);
    CHECK(provenance.find("embed_glyphs.py") != std::string::npos);
    const std::string generated = read_text(root / "src/presenter/glyphs.cpp");
    CHECK(generated.find("Generated by src/presenter/fonts/embed_glyphs.py") !=
          std::string::npos);
    CHECK(generated.find("JetBrainsMono-Regular-Subset.ttf") != std::string::npos);
}

TEST_CASE("presenter: paint_text_cell fills the background and draws the glyph") {
    krcm::display::Surface surface;
    REQUIRE(surface.set_mode(8, 16));
    const EmbeddedGlyphSource glyphs;
    krcm::display::Cell space;
    space.code = ' ';
    space.foreground = kWhite;
    space.background = kBlue;
    krcm::presenter::paint_text_cell(surface, glyphs, space, 0, 0, false);
    for (std::uint32_t index = 0; index < 8 * 16; ++index) {
        CHECK(surface.back()[index] == 0x000000FFu);
    }

    krcm::display::Cell letter;
    letter.code = 'A';
    letter.foreground = kWhite;
    letter.background = kBlue;
    krcm::presenter::paint_text_cell(surface, glyphs, letter, 0, 0, false);
    std::size_t ink = 0;
    for (std::uint32_t index = 0; index < 8 * 16; ++index) {
        const std::uint32_t pixel = surface.back()[index];
        if (pixel != 0x000000FFu) ++ink;
    }
    CHECK(ink > 0);

    // Inverted (the cursor block): the background becomes the foreground colour.
    krcm::presenter::paint_text_cell(surface, glyphs, space, 0, 0, true);
    for (std::uint32_t index = 0; index < 8 * 16; ++index) {
        CHECK(surface.back()[index] == 0x00FFFFFFu);
    }
}

TEST_CASE("presenter: frame views validate geometry and hash pixels") {
    std::vector<std::uint32_t> pixels(6, 0);
    FrameView empty;
    CHECK_FALSE(empty.valid());
    FrameView zero_width(0, 2, 4, pixels.data());
    CHECK_FALSE(zero_width.valid());
    FrameView short_stride(4, 2, 3, pixels.data());
    CHECK_FALSE(short_stride.valid());
    FrameView valid(2, 3, 2, pixels.data(), 4);
    CHECK(valid.valid());
    CHECK(valid.frame_number() == 4);

    const std::uint64_t first = valid.hash();
    pixels[1] = 0x00FF0000u;
    CHECK(valid.hash() != first);
    // The high byte is not interpreted by the frame contract.
    std::vector<std::uint32_t> masked = pixels;
    pixels[1] = 0xABFF0000u;
    masked[1] = 0x00FF0000u;
    CHECK(valid.hash() == FrameView(2, 3, 2, masked.data()).hash());
}

#if defined(KRC_TEST_PRESENTER_SDL2)
TEST_CASE("presenter: SDL teardown is scoped to the presenter's own windows") {
    // A headless driver makes the ownership paths runnable without a display.
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    REQUIRE(SDL_WasInit(0) == 0);

    // A host's own SDL state survives a presenter's open and close.
    REQUIRE(SDL_Init(SDL_INIT_TIMER) == 0);
    {
        PresenterConfig config;
        config.backend = Backend::Sdl2;
        config.window.hidden = true;
        Presenter presenter(config);
        REQUIRE(presenter.valid());
    }
    CHECK(SDL_WasInit(SDL_INIT_TIMER) != 0);
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) == 0);
    SDL_Quit();  // the test's own host state, not the presenter's
    REQUIRE(SDL_WasInit(0) == 0);

    // A host may also initialize SDL after the presenter has opened its window:
    // closing the presenter releases only its own references and must not tear
    // down the host's subsystems (timer or video).
    {
        PresenterConfig config;
        config.backend = Backend::Sdl2;
        config.window.hidden = true;
        Presenter presenter(config);
        REQUIRE(presenter.valid());
        REQUIRE(SDL_Init(SDL_INIT_TIMER) == 0);
        REQUIRE(SDL_Init(SDL_INIT_VIDEO) == 0);
        CHECK(SDL_WasInit(SDL_INIT_TIMER) != 0);
        CHECK(SDL_WasInit(SDL_INIT_VIDEO) != 0);
    }
    CHECK(SDL_WasInit(SDL_INIT_TIMER) != 0);
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) != 0);
    SDL_Quit();  // clean up the host's own state
    REQUIRE(SDL_WasInit(0) == 0);

    // Two windows opened by the presenter: closing the first must not tear down
    // the second window's SDL state; the last close releases the presenter's
    // video reference.
    PresenterConfig config;
    config.backend = Backend::Sdl2;
    config.window.hidden = true;
    auto first = std::make_unique<Presenter>(config);
    REQUIRE(first->valid());
    auto second = std::make_unique<Presenter>(config);
    REQUIRE(second->valid());
    first.reset();
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) != 0);
    CHECK(second->valid());
    second.reset();
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) == 0);
    SDL_Quit();  // release any implicit SDL state left by the test's own init
    CHECK(SDL_WasInit(0) == 0);
}
#endif

#if defined(_WIN32)
TEST_CASE("presenter: Win32 paint stretches with fit=false and letterboxes with fit=true") {
    constexpr std::uint32_t kPaintRed = 0x00FF0000u;
    constexpr std::uint32_t kPaintBlue = 0x000000FFu;
    constexpr std::uint32_t kPaintSentinel = 0x0000FF00u;
    // A 2x1 image: red left, blue right.
    const std::uint32_t pixels[2] = {kPaintRed, kPaintBlue};

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 8;
    info.bmiHeader.biHeight = -2;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    REQUIRE(dc != nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    REQUIRE(bitmap != nullptr);
    REQUIRE(bits != nullptr);
    HGDIOBJ previous = SelectObject(dc, bitmap);

    const auto fill_sentinel = [bits] {
        auto* target = static_cast<std::uint32_t*>(bits);
        for (int index = 0; index < 8 * 2; ++index) target[index] = kPaintSentinel;
    };
    const auto at = [bits](int x, int y) -> std::uint32_t {
        return static_cast<const std::uint32_t*>(bits)[y * 8 + x];
    };

    // fit=false: the 2x1 image covers the whole 8x2 client, stretched.
    fill_sentinel();
    krcm::presenter::detail::paint_frame_win32(dc, 8, 2, 2, 1, pixels, false);
    GdiFlush();
    CHECK(at(0, 0) == kPaintRed);
    CHECK(at(3, 0) == kPaintRed);
    CHECK(at(4, 0) == kPaintBlue);
    CHECK(at(7, 0) == kPaintBlue);
    CHECK(at(0, 1) == kPaintRed);
    CHECK(at(7, 1) == kPaintBlue);

    // fit=true: fit_rect(2x1 into 8x2) is {2,0,4,2}; the sides keep the background.
    fill_sentinel();
    krcm::presenter::detail::paint_frame_win32(dc, 8, 2, 2, 1, pixels, true);
    GdiFlush();
    CHECK(at(0, 0) == kPaintSentinel);
    CHECK(at(1, 0) == kPaintSentinel);
    CHECK(at(2, 0) == kPaintRed);
    CHECK(at(3, 0) == kPaintRed);
    CHECK(at(4, 0) == kPaintBlue);
    CHECK(at(5, 0) == kPaintBlue);
    CHECK(at(6, 0) == kPaintSentinel);
    CHECK(at(7, 0) == kPaintSentinel);
    CHECK(at(2, 1) == kPaintRed);
    CHECK(at(5, 1) == kPaintBlue);

    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}
#endif
