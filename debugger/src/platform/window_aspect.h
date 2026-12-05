#pragma once

#include <algorithm>
#include <cmath>

// Aspect-ratio helpers shared by the two window presenters. Only the popped-out
// VIDEO/DISPLAY window uses them; the main debugger window stays freely
// resizable. The presented frame is the guest's natural pixel grid, so the
// window's client area keeps that aspect and snaps to whole frames on resize.
namespace krdbg::platform {

// The aspect before the first real frame arrives. The common text display is
// 80x30, but the frame's actual pixels and aspect arrive with the first
// present() and replace this value.
inline constexpr double kDefaultPopoutAspect = 4.0 / 3.0;

// Adjusts a client size to `aspect`, keeping the smaller dimension and widening
// or shortening the other one. Sizes below 1 are clamped so a present is never
// asked for an empty window.
struct ClientSize {
    int width = 1;
    int height = 1;
};

inline ClientSize lock_client_aspect(int width, int height, double aspect) {
    ClientSize locked;
    locked.width = std::max(1, width);
    locked.height = std::max(1, height);
    if (!(aspect > 0.0)) {
        return locked;
    }
    const double current = static_cast<double>(locked.width) /
                           static_cast<double>(locked.height);
    if (current > aspect) {
        locked.width = std::max(
            1, static_cast<int>(std::lround(locked.height * aspect)));
    } else if (current < aspect) {
        locked.height = std::max(
            1, static_cast<int>(std::lround(locked.width / aspect)));
    }
    return locked;
}

// Pins a resized pop-out client to a whole multiple of the presented frame.
// The frame is the guest's natural pixel grid, so an integer multiple is an
// exact nearest-neighbour enlargement: no glyph edge falls between pixels and
// the presenter never applies a fractional scale.
inline ClientSize snap_client_to_whole_frames(ClientSize size, int frame_width,
                                              int frame_height) {
    if (frame_width <= 0 || frame_height <= 0) {
        return size;
    }
    const double scale = std::max(
        static_cast<double>(size.width) / static_cast<double>(frame_width),
        static_cast<double>(size.height) / static_cast<double>(frame_height));
    const int multiple = std::max(1, static_cast<int>(std::lround(scale)));
    return ClientSize{frame_width * multiple, frame_height * multiple};
}

// Pins a resized text-display pop-out to whole character cells. The frame is
// the host-rendered text grid, so cell-sized steps let a drag change one or two
// cells at a time instead of rounding back until the next whole-frame multiple.
inline ClientSize snap_client_to_cells(ClientSize size, int cell_width,
                                       int cell_height) {
    if (cell_width <= 0 || cell_height <= 0) {
        return size;
    }
    const auto cells = [](int pixels, int cell) {
        return std::max(1, static_cast<int>(
                              std::lround(static_cast<double>(pixels) /
                                          static_cast<double>(cell))));
    };
    return ClientSize{cells(size.width, cell_width) * cell_width,
                      cells(size.height, cell_height) * cell_height};
}

} // namespace krdbg::platform
