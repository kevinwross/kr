// The deterministic screenshot driver for the presenter: renders a fixed text
// scene through the null backend and writes it as a PPM. The committed golden in
// tests/fixtures/presenter/ is compared byte for byte by
// cmake/CheckPresenterGolden.cmake; the scene must therefore stay fixed, and the
// image is host-independent (the glyph bitmap is compiled data and every drawing
// operation is integer).

#include <cstdint>
#include <cstdio>
#include <string>

#include "krcm/display/display_abi.h"
#include "krcm/display/text_display.h"
#include "krcm/presenter/content.h"
#include "krcm/presenter/presenter.h"
#include "krcm/presenter/window.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <output.ppm>\n", argv[0]);
        return 2;
    }

    // 20x6 cells: 160x96 pixels at the package's 8x16 glyph cell.
    krcm::display::TextDisplay display(6, 20, krcm::display::kDefaultForeground,
                                      krcm::display::kDefaultBackground);
    display.put_string("krc-presenter 0.2");
    display.put_string("8x16 bitmap font");
    display.set_color(0xFF66FF99u, krcm::display::kDefaultBackground);
    display.put_string("JetBrains Mono");
    display.set_color(krcm::display::kDefaultForeground,
                      krcm::display::kDefaultBackground);
    // A visible cursor on the fourth row, and one coloured background cell.
    display.set_cursor(3, 5);
    display.set_color(krcm::display::kDefaultForeground, 0xFF332266u);
    display.put_string("cursor");
    display.set_color(krcm::display::kDefaultForeground,
                      krcm::display::kDefaultBackground);

    krcm::presenter::PresenterConfig config;
    config.backend = krcm::presenter::Backend::Null;
    config.show_cursor = true;
    // The committed golden pins the font asset at its native 8x16 cell so a glyph
    // or renderer change is the only thing that can move it. The shipped
    // presentation default (130%, 10x21 cells) is covered by the unit rows.
    config.font_scale = 100;
    krcm::presenter::Presenter presenter(config);
    if (!presenter.valid()) {
        std::fprintf(stderr, "the null presenter did not initialise\n");
        return 3;
    }
    presenter.set_content(krcm::presenter::Content::of_text(display));
    // Two pumps: the first paints and presents, the second proves the diff gate
    // leaves an unchanged frame alone.
    if (presenter.run(krcm::presenter::RunOptions{2, 0}) != 2) {
        std::fprintf(stderr, "the presenter loop stopped early\n");
        return 4;
    }
    if (presenter.stats().presents != 1) {
        std::fprintf(stderr, "unexpected present count %llu\n",
                     static_cast<unsigned long long>(presenter.stats().presents));
        return 5;
    }
    if (!presenter.screenshot_ppm(argv[1])) {
        std::fprintf(stderr, "could not write %s\n", argv[1]);
        return 6;
    }
    std::printf("presenter golden: %ux%u hash %llu\n",
                static_cast<unsigned>(presenter.presentation_width()),
                static_cast<unsigned>(presenter.presentation_height()),
                static_cast<unsigned long long>(presenter.presentation_hash()));
    return 0;
}
