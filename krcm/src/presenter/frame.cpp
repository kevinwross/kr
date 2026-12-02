#include "krcm/presenter/frame.h"

#include <cstddef>

namespace krcm::presenter {
namespace {

constexpr std::uint32_t kColorMask = 0x00FFFFFFu;
constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

void hash_byte(std::uint64_t& hash, std::uint8_t byte) noexcept {
    hash ^= byte;
    hash *= kFnvPrime;
}

// Host-independent: every word is hashed least-significant byte first, so the
// answer does not depend on the host's byte order.
void hash_word(std::uint64_t& hash, std::uint32_t word) noexcept {
    hash_byte(hash, static_cast<std::uint8_t>(word & 0xFFu));
    hash_byte(hash, static_cast<std::uint8_t>((word >> 8) & 0xFFu));
    hash_byte(hash, static_cast<std::uint8_t>((word >> 16) & 0xFFu));
    hash_byte(hash, static_cast<std::uint8_t>((word >> 24) & 0xFFu));
}

[[nodiscard]] bool geometry_supported(std::uint32_t width, std::uint32_t height,
                                      std::uint32_t stride) noexcept {
    if (width == 0 || height == 0) return false;
    if (width > FrameView::kMaxDimension || height > FrameView::kMaxDimension) {
        return false;
    }
    if (stride < width) return false;
    return static_cast<std::uint64_t>(stride) * height <= FrameView::kMaxPixels;
}

}  // namespace

FrameView::FrameView(std::uint32_t width, std::uint32_t height, std::uint32_t stride,
                     const std::uint32_t* pixels, std::uint64_t frame_number) noexcept
    : width_(width),
      height_(height),
      stride_(stride),
      pixels_(pixels),
      frame_number_(frame_number) {}

bool FrameView::valid() const noexcept {
    return pixels_ != nullptr && geometry_supported(width_, height_, stride_);
}

std::uint64_t FrameView::hash() const noexcept {
    std::uint64_t hash = kFnvOffset;
    hash_word(hash, width_);
    hash_word(hash, height_);
    hash_word(hash, stride_);
    if (!valid()) {
        return hash;
    }
    for (std::uint32_t row = 0; row < height_; ++row) {
        const std::uint32_t* line = pixels_ + static_cast<std::size_t>(row) * stride_;
        for (std::uint32_t column = 0; column < width_; ++column) {
            hash_word(hash, line[column] & kColorMask);
        }
    }
    return hash;
}

FrameView make_frame_view(const FrameAccessor& accessor) noexcept {
    FrameView view(accessor.frame_width(), accessor.frame_height(),
                   accessor.frame_stride(), accessor.frame_pixels(),
                   accessor.frame_number());
    return view.valid() ? view : FrameView{};
}

}  // namespace krcm::presenter
