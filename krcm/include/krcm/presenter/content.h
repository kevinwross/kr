#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "krcm/display/display_abi.h"
#include "krcm/display/surface.h"
#include "krcm/display/text_display.h"
#include "krcm/presenter/frame.h"

// The presenter's content model and its rendering primitives: the embedded glyph
// source, the text snapshot/diff that gates repaints, and the value that names
// what a presenter renders. The presenter owns the font (ADR 0074); krcm::display
// carries the GlyphSource interface and the Surface the text is composed into,
// and no glyph data of its own.

namespace krcm::presenter {

// The presenter's built-in font: 8x16 grayscale coverage for printable ASCII,
// rasterised from JetBrains Mono Regular (SIL Open Font License 1.1) — see
// fonts/ under the package, which ships the source subset, the licence and the
// provenance. The cell is fixed at 8x16 so the shared display's default 80x30
// grid composes to 640x480.
//
// A code outside kFirstCode..kLastCode draws nothing; the display ABI never
// stores a control code in a cell.
class EmbeddedGlyphSource final : public krcm::display::GlyphSource {
public:
    static constexpr std::uint32_t kCellWidth = 8;
    static constexpr std::uint32_t kCellHeight = 16;
    static constexpr std::uint16_t kFirstCode = 32;
    static constexpr std::uint16_t kLastCode = 126;
    static constexpr std::size_t kGlyphCount =
        static_cast<std::size_t>(kLastCode) - kFirstCode + 1;

    EmbeddedGlyphSource() = default;

    [[nodiscard]] std::uint32_t cell_width() const noexcept override {
        return kCellWidth;
    }
    [[nodiscard]] std::uint32_t cell_height() const noexcept override {
        return kCellHeight;
    }
    // Draws the code's coverage in `foreground`, blending over the surface's
    // current pixels. The cell's background is the caller's (paint_text_cell()).
    void draw(krcm::display::Surface& surface, std::uint16_t code, std::int32_t x,
              std::int32_t y, std::uint32_t foreground) const override;

    // The glyph's row-major kCellHeight x kCellWidth coverage, one byte per
    // pixel, or nullptr for a code outside the printable range. 0 is background
    // and 255 is full ink; this is the package's font data.
    [[nodiscard]] static const std::uint8_t* glyph_bitmap(std::uint16_t code) noexcept;

    // Stable identity and licensing of the shipped font, for a consumer that
    // displays or records provenance. The licence text itself is installed next
    // to the package (share/krcm/presenter/fonts, exposed as
    // KRC_PRESENTER_FONTS_DIR by krc-presenter-config.cmake).
    [[nodiscard]] static constexpr std::string_view font_name() noexcept {
        return "JetBrains Mono Regular";
    }
    [[nodiscard]] static constexpr std::string_view font_licence() noexcept {
        return "SIL Open Font License 1.1";
    }
    [[nodiscard]] static constexpr std::string_view font_copyright() noexcept {
        return "Copyright 2020 The JetBrains Mono Project Authors";
    }
};

// The package's single embedded glyph source.
[[nodiscard]] const krcm::display::GlyphSource& embedded_glyphs() noexcept;

// The presentation font scale, in percent: the size of a text-display cell in the
// composed image and the window. It is independent of a host's own UI scale and
// is the same 50-200% range and 130% default as the krdbg DISPLAY terminal
// (`ui.display_font_scale`). A framebuffer is presented at its native size and is
// never scaled by this value.
inline constexpr int kMinFontScale = 50;
inline constexpr int kMaxFontScale = 200;
inline constexpr int kDefaultFontScale = 130;

// The pixel size of one text cell at a font scale. The embedded 8x16 cell is
// reproduced exactly at 100%; another scale rounds each axis to the nearest pixel
// independently (130% is 10x21) and never produces a zero dimension. The scale is
// clamped to kMinFontScale..kMaxFontScale.
struct TextCellMetrics {
    std::uint32_t width = EmbeddedGlyphSource::kCellWidth;
    std::uint32_t height = EmbeddedGlyphSource::kCellHeight;

    friend bool operator==(const TextCellMetrics&, const TextCellMetrics&) = default;
};

[[nodiscard]] TextCellMetrics text_cell_metrics(const krcm::display::GlyphSource& glyphs,
                                                int font_scale) noexcept;

// The whole-cell grid a text window client area asks for when the user drags it:
// each axis is rounded to the nearest cell (at least one) and the result is
// checked with TextDisplay::valid_geometry. False means "do not apply the drag";
// the caller keeps its grid and snaps the window back. A non-positive argument is
// also false.
[[nodiscard]] bool text_grid_for_client_size(int client_width, int client_height,
                                             int cell_width, int cell_height,
                                             std::uint16_t& rows,
                                             std::uint16_t& columns) noexcept;

// A copy of the cells and cursor a presenter last painted, used to repaint only
// what changed. `cells` is row-major with rows * cols entries when valid.
struct TextSnapshot {
    std::uint16_t rows = 0;
    std::uint16_t cols = 0;
    std::vector<krcm::display::Cell> cells;
    std::uint16_t cursor_row = 0;
    std::uint16_t cursor_col = 0;
    bool cursor_visible = true;

    [[nodiscard]] bool valid() const noexcept;
};

[[nodiscard]] TextSnapshot snapshot_text(const krcm::display::TextDisplay& display);

// The repaint decision between two snapshots: which cells changed, and whether
// the geometry or the cursor did. `cells` lists unique row-major indexes in
// discovery order; it includes the previous and the next cursor cell while
// visible, so an old inverse block is cleared and a new one drawn. On a geometry
// change the whole frame must be repainted and `cells` is empty.
struct TextDiff {
    bool geometry_changed = false;
    bool changed = false;
    bool cursor_changed = false;
    std::vector<std::size_t> cells;
};

// `previous` must have been produced by snapshot_text. A snapshot that is invalid
// (never taken, or taken from a different geometry) asks for a full repaint.
[[nodiscard]] TextDiff diff_text(const TextSnapshot& previous,
                                 const TextSnapshot& next);
[[nodiscard]] TextDiff diff_text(const TextSnapshot& previous,
                                 const krcm::display::TextDisplay& next);

// What a presenter renders. The value does not own the device: the referenced
// TextDisplay or FrameAccessor must outlive the presenter's use of the content.
enum class ContentKind : std::uint8_t { None = 0, Text, Frame };

class Content {
public:
    Content() = default;

    [[nodiscard]] static Content none() noexcept;
    [[nodiscard]] static Content of_text(const krcm::display::TextDisplay& display) noexcept;
    [[nodiscard]] static Content of_frame(const FrameAccessor& accessor) noexcept;

    [[nodiscard]] ContentKind kind() const noexcept { return kind_; }
    // The referenced display, or nullptr unless kind() is Text.
    [[nodiscard]] const krcm::display::TextDisplay* text() const noexcept {
        return kind_ == ContentKind::Text ? text_ : nullptr;
    }
    // The referenced accessor, or nullptr unless kind() is Frame.
    [[nodiscard]] const FrameAccessor* frame() const noexcept {
        return kind_ == ContentKind::Frame ? frame_ : nullptr;
    }

    friend bool operator==(const Content&, const Content&) = default;

private:
    ContentKind kind_ = ContentKind::None;
    const krcm::display::TextDisplay* text_ = nullptr;
    const FrameAccessor* frame_ = nullptr;
};

// Composes one cell into `surface` at the cell grid position (row, col): the
// background rectangle, then the glyph in the foreground colour. `inverted`
// draws the cursor block — background and foreground swapped — which is how the
// presenter shows the TextDisplay cursor. The surface clips.
void paint_text_cell(krcm::display::Surface& surface,
                     const krcm::display::GlyphSource& glyphs,
                     const krcm::display::Cell& cell, std::uint16_t row,
                     std::uint16_t col, bool inverted);

}  // namespace krcm::presenter
