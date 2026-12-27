#include "test_framework.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "krdbg/canvas.h"

namespace {

using krdbg::Canvas;
using krdbg::Color;
using krdbg::FontRole;
using krdbg::Rect;

constexpr Color kRed{255, 0, 0, 255};
constexpr Color kBlue{0, 0, 255, 255};

bool has_non_background_pixel(const Canvas& canvas) {
    for (std::uint32_t pixel : canvas.pixels()) {
        if (pixel != 0xFF101418U) {
            return true;
        }
    }
    return false;
}

} // namespace

KRDBG_TEST(canvas_font_scale_changes_the_metrics) {
    using krdbg::FontScope;
    Canvas::set_font_scale(100);  // the debugger UI default
    Canvas::set_display_font_scale(130);  // the guest DISPLAY default
    CHECK_EQ(Canvas::font_scale(), 100);
    CHECK_EQ(Canvas::display_font_scale(), 130);

    // The guest DISPLAY default is larger than the debugger default: the two
    // scopes load independent faces, so their metrics differ at their defaults.
    const int ui_height = Canvas::text_height(FontRole::Mono);
    const int display_height = Canvas::text_height(FontRole::Mono, FontScope::Display);
    CHECK(display_height > ui_height);

    // Raising the debugger scale reloads only the UI faces; the display metrics
    // are untouched.
    Canvas::set_font_scale(140);
    CHECK_EQ(Canvas::font_scale(), 140);
    CHECK(Canvas::text_height(FontRole::Mono) > ui_height);
    CHECK_EQ(Canvas::text_height(FontRole::Mono, FontScope::Display), display_height);

    // Raising the display scale reloads only the display faces; the UI metrics
    // are untouched.
    Canvas::set_display_font_scale(180);
    CHECK_EQ(Canvas::display_font_scale(), 180);
    CHECK(Canvas::text_height(FontRole::MonoSmall, FontScope::Display) >
          Canvas::text_height(FontRole::MonoSmall));
    const int ui_small = Canvas::text_height(FontRole::MonoSmall);
    Canvas::set_display_font_scale(100);
    CHECK_EQ(Canvas::text_height(FontRole::MonoSmall), ui_small);

    // Both setters clamp to the documented 50-200% presentation range.
    Canvas::set_font_scale(10);
    CHECK_EQ(Canvas::font_scale(), Canvas::kMinFontScale);
    Canvas::set_font_scale(500);
    CHECK_EQ(Canvas::font_scale(), Canvas::kMaxFontScale);
    Canvas::set_display_font_scale(10);
    CHECK_EQ(Canvas::display_font_scale(), Canvas::kMinFontScale);
    Canvas::set_display_font_scale(500);
    CHECK_EQ(Canvas::display_font_scale(), Canvas::kMaxFontScale);

    Canvas::set_font_scale(100);
    Canvas::set_display_font_scale(130);
}

KRDBG_TEST(canvas_font_scopes_measure_and_draw_independently) {
    using krdbg::FontScope;
    Canvas::set_font_scale(100);
    Canvas::set_display_font_scale(130);
    // Explicit scope overloads choose the faces used by a drawing call, not the
    // order in which the scales were set.
    const int ui_width = Canvas::text_width("M", FontRole::MonoSmall, 1,
                                            FontScope::Ui);
    const int display_width = Canvas::text_width("M", FontRole::MonoSmall, 1,
                                                 FontScope::Display);
    CHECK(display_width > ui_width);
    CHECK_EQ(Canvas::text_width("MMMM", FontRole::MonoSmall, 1, FontScope::Display),
             4 * display_width);

    Canvas canvas(160, 40);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.text(2, 2, "M", kRed, FontRole::MonoSmall, 1, FontScope::Display);
    // The rendered glyph must occupy the display face's cell, which is taller
    // than the UI cell at the same origin. (Antialiased coverage means the
    // check is "any non-background pixel", not an exact colour.)
    bool painted_below_ui_cell = false;
    const int ui_cell_bottom =
        2 + Canvas::text_height(FontRole::MonoSmall, FontScope::Ui);
    for (int y = ui_cell_bottom; y < canvas.height(); ++y) {
        for (int x = 0; x < canvas.width(); ++x) {
            painted_below_ui_cell =
                painted_below_ui_cell || canvas.pixel_at(x, y) != 0xFF101418U;
        }
    }
    CHECK(painted_below_ui_cell);
}

KRDBG_TEST(canvas_text_clip_keeps_glyph_ink_inside_the_cell) {
    using krdbg::FontScope;
    Canvas::set_font_scale(100);
    Canvas::set_display_font_scale(130);
    const int cell_width = Canvas::text_width("M", FontRole::MonoSmall, 1,
                                              FontScope::Display);
    const int cell_height =
        Canvas::text_height(FontRole::MonoSmall, FontScope::Display);
    const Rect cell{cell_width, cell_height, cell_width, cell_height};
    bool saw_overhang = false;
    for (char code = 33; code < 127; ++code) {
        const std::string glyph(1, code);

        Canvas unclipped(cell_width * 3, cell_height * 3);
        unclipped.clear(Color{0, 0, 0, 255});
        unclipped.text(cell.x, cell.y, glyph, kRed, FontRole::MonoSmall, 1,
                       FontScope::Display);

        Canvas clipped(cell_width * 3, cell_height * 3);
        clipped.clear(Color{0, 0, 0, 255});
        clipped.text(cell.x, cell.y, glyph, kRed, FontRole::MonoSmall, 1,
                     FontScope::Display, cell);
        for (int y = 0; y < clipped.height(); ++y) {
            for (int x = 0; x < clipped.width(); ++x) {
                if (cell.contains(x, y)) {
                    continue;
                }
                if (unclipped.pixel_at(x, y) != 0xFF000000U) {
                    saw_overhang = true;
                }
                CHECK_EQ(clipped.pixel_at(x, y), 0xFF000000U);
            }
        }
    }
    // Some display-face glyphs have ink beyond their advance; without the
    // clip that overhang leaked into an adjacent unchanged cell and stayed
    // behind when a line scrolled.
    CHECK(saw_overhang);
}

KRDBG_TEST(canvas_fill_sets_only_the_requested_rect) {
    Canvas canvas(8, 8);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.fill(Rect{1, 1, 2, 2}, kRed);
    CHECK_EQ(canvas.pixel_at(1, 1), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(2, 2), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(0, 0), 0xFF000000U);
    CHECK_EQ(canvas.pixel_at(3, 3), 0xFF000000U);
}

KRDBG_TEST(canvas_frame_draws_only_the_border) {
    Canvas canvas(6, 6);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.frame(Rect{1, 1, 4, 4}, kRed);
    CHECK_EQ(canvas.pixel_at(1, 1), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(4, 1), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(1, 4), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(4, 4), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(2, 2), 0xFF000000U);
    CHECK_EQ(canvas.pixel_at(3, 3), 0xFF000000U);
}

KRDBG_TEST(canvas_clips_rectangles_at_the_edge) {
    Canvas canvas(4, 4);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.fill(Rect{-2, -2, 4, 4}, kBlue);
    CHECK_EQ(canvas.pixel_at(0, 0), 0xFF0000FFU);
    CHECK_EQ(canvas.pixel_at(1, 1), 0xFF0000FFU);
    CHECK_EQ(canvas.pixel_at(2, 2), 0xFF000000U);
    CHECK_EQ(canvas.pixel_at(-1, -1), 0U);
    CHECK_EQ(canvas.pixel_at(4, 4), 0U);
}

KRDBG_TEST(canvas_alpha_blends_over_the_destination) {
    Canvas canvas(2, 2);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.pixel(0, 0, Color{255, 255, 255, 128});
    const std::uint32_t blended = canvas.pixel_at(0, 0);
    const std::uint32_t red = (blended >> 16) & 0xFFU;
    CHECK(red > 120U && red < 135U);
    CHECK_EQ(blended >> 24, 0xFFU);
}

KRDBG_TEST(canvas_line_marks_the_endpoints) {
    Canvas canvas(8, 3);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.line(1, 1, 6, 1, kRed);
    CHECK_EQ(canvas.pixel_at(1, 1), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(6, 1), 0xFFFF0000U);
    CHECK_EQ(canvas.pixel_at(0, 0), 0xFF000000U);
}

KRDBG_TEST(canvas_text_measuring_and_drawing_are_deterministic) {
    const int wide = Canvas::text_width("M", FontRole::Ui);
    const int narrow = Canvas::text_width("i", FontRole::Ui);
    CHECK(wide > narrow);
    CHECK(Canvas::text_width("MMMM", FontRole::Mono) ==
          Canvas::text_width("iiii", FontRole::Mono));
    CHECK(Canvas::text_height(FontRole::Mono) > 0);

    Canvas canvas(120, 32);
    canvas.clear(Color{0, 0, 0, 255});
    canvas.text(2, 2, "krdbg", kRed, FontRole::Ui);
    CHECK(has_non_background_pixel(canvas));
    CHECK(Canvas::text_width("", FontRole::Ui) == 0);
}

KRDBG_TEST(canvas_hash_is_stable_and_pixel_sensitive) {
    Canvas first(16, 16);
    Canvas second(16, 16);
    const auto draw = [](Canvas& canvas) {
        canvas.clear(Color{10, 20, 30, 255});
        canvas.fill(Rect{2, 2, 5, 5}, Color{200, 100, 50, 255});
        canvas.text(1, 1, "ok", Color{255, 255, 255, 255}, FontRole::MonoSmall);
    };
    draw(first);
    draw(second);
    CHECK_EQ(first.hash(), second.hash());
    CHECK(first.hash() != 0U);
    first.pixel(15, 15, kRed);
    CHECK(first.hash() != second.hash());
}

KRDBG_TEST(canvas_ppm_header_and_bytes_are_p6) {
    Canvas canvas(2, 2);
    canvas.clear(Color{255, 0, 0, 255});

    const std::filesystem::path path =
        std::filesystem::current_path() / "krdbg_canvas_test.ppm";
    CHECK(canvas.write_ppm(path.string()));

    std::ifstream input(path, std::ios::binary);
    CHECK(input.good());
    const std::vector<char> bytes((std::istreambuf_iterator<char>(input)),
                                  std::istreambuf_iterator<char>());
    input.close();
    std::error_code ignored;
    std::filesystem::remove(path, ignored);

    const std::string header = "P6\n2 2\n255\n";
    CHECK_EQ(bytes.size(), header.size() + 12U);
    if (bytes.size() == header.size() + 12U) {
        CHECK(std::equal(header.begin(), header.end(), bytes.begin()));
        for (std::size_t index = header.size(); index < bytes.size(); index += 3) {
            CHECK_EQ(static_cast<unsigned char>(bytes[index + 0]), 0xFFU);
            CHECK_EQ(static_cast<unsigned char>(bytes[index + 1]), 0x00U);
            CHECK_EQ(static_cast<unsigned char>(bytes[index + 2]), 0x00U);
        }
    }
}
