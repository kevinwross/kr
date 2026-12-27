#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace krdbg {

// The font roles fixed by PLAN.md M0.3.3. A role selects a typeface and a
// pixel height; the rasterizer and the embedded faces are in src/ui.
enum class FontRole { Ui, UiBold, Mono, MonoSmall };

// Which presentation font scale a drawing call uses. The debugger surface's
// `ui.font_scale` drives `Ui` (toolbar, panels, status bar, settings dialog and
// code text); the guest DISPLAY panel and pop-out use `Display` through
// `ui.display_font_scale`. Each scope keeps its own cached faces, so reloading
// one never changes the other's metrics: a display-scale change cannot leak
// into debugger layout or glyphs.
enum class FontScope { Ui, Display };

struct Color {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

struct Point {
    int x = 0;
    int y = 0;
};

struct Rect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool contains(int px, int py) const {
        return px >= x && py >= y && px < x + width && py < y + height;
    }

    [[nodiscard]] bool empty() const { return width <= 0 || height <= 0; }
};

// A software ARGB8888 surface. Every platform presenter blits this buffer
// unchanged, so the same drawing code produces the same pixels headlessly and
// in a window. Pixels are packed as 0xAARRGGBB.
class Canvas {
public:
    struct FontFace;

    Canvas(int width, int height);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    Canvas& operator=(Canvas&&) = delete;

    void clear(Color color);
    void fill(Rect rect, Color color);
    void frame(Rect rect, Color color, int thickness = 1);
    void pixel(int x, int y, Color color);
    void line(int x0, int y0, int x1, int y1, Color color);

    // Draws one line of text. A newline returns the cursor to `x` and advances
    // by the line height. Unknown bytes render as '?'. `font_scope` selects
    // which presentation scale's faces draw and measure the text.
    // When `clip` is non-empty, ink is confined to that rectangle; a cell grid
    // uses this so one cell's glyph overhang cannot leak into its neighbour.
    void text(int x, int y, std::string_view value, Color color,
              FontRole role = FontRole::Mono, int scale = 1,
              FontScope font_scope = FontScope::Ui, Rect clip = {});
    [[nodiscard]] static int text_width(std::string_view value,
                                        FontRole role = FontRole::Mono,
                                        int scale = 1,
                                        FontScope font_scope = FontScope::Ui);
    [[nodiscard]] static int text_height(
        FontRole role = FontRole::Mono,
        FontScope font_scope = FontScope::Ui);

    // The two presentation font scales, percentages of the built-in pixel
    // heights. The surface reads `ui.font_scale` and `ui.display_font_scale` at
    // startup and after APPLY and sets both here; each scope's faces are
    // reloaded lazily when its own value changes. Values are clamped to
    // [kMinFontScale, kMaxFontScale] so an out-of-range stored document cannot
    // ask the rasterizer for an unusable size.
    static constexpr int kMinFontScale = 50;
    static constexpr int kMaxFontScale = 200;
    static void set_font_scale(int percent);
    [[nodiscard]] static int font_scale();
    static void set_display_font_scale(int percent);
    [[nodiscard]] static int display_font_scale();

    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] const std::vector<std::uint32_t>& pixels() const { return pixels_; }
    [[nodiscard]] std::uint32_t pixel_at(int x, int y) const;

    // FNV-1a over the packed pixels. Stable across hosts for the same drawing
    // commands; this is the golden-screenshot value.
    [[nodiscard]] std::uint64_t hash() const;

    // Writes a binary PPM (P6) with no image library. Returns false when the
    // file cannot be opened or written.
    [[nodiscard]] bool write_ppm(const std::string& path) const;

private:
    [[nodiscard]] static std::uint32_t pack(Color color);
    [[nodiscard]] static const FontFace& font(FontRole role, FontScope font_scope);
    void blend_pixel(int x, int y, std::uint32_t packed, std::uint8_t alpha);

    int width_ = 0;
    int height_ = 0;
    std::vector<std::uint32_t> pixels_;
};

} // namespace krdbg
