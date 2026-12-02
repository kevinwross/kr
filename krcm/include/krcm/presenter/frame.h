#pragma once

#include <cstdint>

// The presenter's frame contract (ADR 0074): the presenter renders a VM's own
// committed frame through a read-only view, and never adopts a framebuffer or
// changes a VM's device model. A VM implements FrameAccessor over its existing
// committed-image storage and the presenter composes no copy of it.

namespace krcm::presenter {

// The committed-frame accessor a VM supplies. The frame is XRGB8888, the shared
// display ABI's pixel layout: the high byte is not interpreted. `stride` is in
// pixels, not bytes, and may exceed the width.
//
// Threading and lifetime are the accessor's: the presenter calls these on the
// thread that pumps it, between a commit and the next draw, and reads pixels only
// while presenting or writing a screenshot. A VM that draws while the presenter
// reads must synchronise outside this interface.
class FrameAccessor {
public:
    virtual ~FrameAccessor() = default;
    [[nodiscard]] virtual std::uint32_t frame_width() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t frame_height() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t frame_stride() const noexcept = 0;
    [[nodiscard]] virtual const std::uint32_t* frame_pixels() const noexcept = 0;
    // A counter that strictly increases each time a new frame is committed. A VM
    // that does not track one returns 0 for every frame; the presenter then gates
    // on the frame content hash instead.
    [[nodiscard]] virtual std::uint64_t frame_number() const noexcept = 0;
};

// A non-owning view of one committed frame. The view is valid only while the
// accessor (or the storage it points into) is alive and unchanged.
class FrameView {
public:
    // Matches krcm::display::Surface's limits so a presenter refuses the same
    // geometry the display core would.
    static constexpr std::uint32_t kMaxDimension = 4096;
    static constexpr std::uint64_t kMaxPixels = 16'000'000;

    FrameView() = default;
    FrameView(std::uint32_t width, std::uint32_t height, std::uint32_t stride,
              const std::uint32_t* pixels, std::uint64_t frame_number = 0) noexcept;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    // Pixels per row.
    [[nodiscard]] std::uint32_t stride() const noexcept { return stride_; }
    [[nodiscard]] const std::uint32_t* pixels() const noexcept { return pixels_; }
    [[nodiscard]] std::uint64_t frame_number() const noexcept { return frame_number_; }

    // A deterministic hash of the geometry and the committed pixels, byte by byte
    // in host-independent order. The high byte of a colour is ignored, matching
    // krcm::display::Surface's storage rule. Two views with the same geometry and
    // pixels hash the same regardless of host endianness.
    [[nodiscard]] std::uint64_t hash() const noexcept;

private:
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t stride_ = 0;
    const std::uint32_t* pixels_ = nullptr;
    std::uint64_t frame_number_ = 0;
};

// Builds a view of the accessor's current committed frame. The returned view is
// invalid when the accessor reports a geometry the presenter cannot present.
[[nodiscard]] FrameView make_frame_view(const FrameAccessor& accessor) noexcept;

}  // namespace krcm::presenter
