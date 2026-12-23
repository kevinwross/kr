#include "doctest.h"

#include "kr32/core/devices.h"

namespace {

using namespace kr32::core;

std::uint32_t pixel(FramebufferDevice& framebuffer, int x, int y) {
    const std::size_t offset = framebuffer.back_offset() +
                               static_cast<std::size_t>(y) * framebuffer.stride() +
                               static_cast<std::size_t>(x) * 4U;
    const std::vector<std::uint8_t>& vram = framebuffer.vram();
    if (offset + 4U > vram.size()) {
        return 0;
    }
    return static_cast<std::uint32_t>(vram[offset]) |
           (static_cast<std::uint32_t>(vram[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(vram[offset + 2]) << 16);
}

void set_mode(DeviceBus& bus, std::uint32_t width, std::uint32_t height) {
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Width, width);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Height, height);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Format, 1);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Front, 0);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Back, 0);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Control, 1);
    (void)bus.write32(kFramebufferControlBase + FramebufferDevice::Flip, 1);
}

void argument(DeviceBus& bus, std::uint32_t index, std::uint32_t value) {
    (void)bus.write32(kGraphicsBase + GraphicsDevice::ArgumentBase + index * 4U,
                      value);
}

void command(DeviceBus& bus, GraphicsDevice::Op op) {
    (void)bus.write32(kGraphicsBase + GraphicsDevice::CommandRegister,
                      static_cast<std::uint32_t>(op));
    (void)bus.write32(kGraphicsBase + GraphicsDevice::Doorbell, 1);
}

std::uint32_t status(DeviceBus& bus) {
    std::uint32_t value = 0;
    (void)bus.read32(kGraphicsBase + GraphicsDevice::StatusRegister, value);
    return value;
}

} // namespace

TEST_CASE("graphics device reports its id") {
    DeviceBus bus;
    std::uint32_t id = 0;
    REQUIRE(bus.read32(kGraphicsBase + GraphicsDevice::IdRegister, id));
    CHECK(id == GraphicsDevice::IdValue);
}

TEST_CASE("fill rect honours the clip and paints the requested colour") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 10);  // x
    argument(bus, 1, 10);  // y
    argument(bus, 2, 20);  // width
    argument(bus, 3, 20);  // height
    command(bus, GraphicsDevice::Op::SetClip);
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, 100);
    argument(bus, 3, 100);
    argument(bus, 4, 0x00FF'0000U);
    command(bus, GraphicsDevice::Op::FillRect);
    CHECK(pixel(bus.framebuffer(), 10, 10) == 0x00FF'0000U);
    CHECK(pixel(bus.framebuffer(), 29, 29) == 0x00FF'0000U);
    CHECK(pixel(bus.framebuffer(), 5, 5) == 0);
    CHECK(pixel(bus.framebuffer(), 30, 30) == 0);
}

TEST_CASE("copy rect duplicates a region") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, 10);
    argument(bus, 3, 10);
    argument(bus, 4, 0x0000'FF00U);
    command(bus, GraphicsDevice::Op::FillRect);

    argument(bus, 0, 0);   // source offset in VRAM
    argument(bus, 1, 40);  // destination x
    argument(bus, 2, 40);  // destination y
    argument(bus, 3, 10);  // width
    argument(bus, 4, 10);  // height
    command(bus, GraphicsDevice::Op::CopyRect);
    CHECK(pixel(bus.framebuffer(), 45, 45) == 0x0000'FF00U);
    CHECK(pixel(bus.framebuffer(), 0, 0) == 0x0000'FF00U);
}

TEST_CASE("draw line includes both endpoints") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, 10);
    argument(bus, 3, 0);
    argument(bus, 4, 0x0000'00FFU);
    command(bus, GraphicsDevice::Op::DrawLine);
    CHECK(pixel(bus.framebuffer(), 0, 0) == 0x0000'00FFU);
    CHECK(pixel(bus.framebuffer(), 5, 0) == 0x0000'00FFU);
    CHECK(pixel(bus.framebuffer(), 10, 0) == 0x0000'00FFU);
    CHECK(pixel(bus.framebuffer(), 11, 0) == 0);
}

TEST_CASE("draw text reads characters from vram") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    constexpr std::uint32_t kTextAddress = 0x0010'0000U;
    bus.framebuffer().vram()[kTextAddress] = 'A';
    argument(bus, 0, 0);                 // x
    argument(bus, 1, 0);                 // y
    argument(bus, 2, kTextAddress);      // text pointer
    argument(bus, 3, 1);                 // length
    argument(bus, 4, 0x00FF'FFFFU);      // foreground
    argument(bus, 5, 0x0000'0000U);      // background
    command(bus, GraphicsDevice::Op::DrawText);

    bool saw_foreground = false;
    for (int y = 0; y < 20; ++y) {
        for (int x = 0; x < 10; ++x) {
            saw_foreground = saw_foreground ||
                             pixel(bus.framebuffer(), x, y) == 0x00FF'FFFFU;
        }
    }
    CHECK(saw_foreground);
}

TEST_CASE("flip commits the frame and advances the counter") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    const std::uint32_t before = bus.framebuffer().frame_number();
    command(bus, GraphicsDevice::Op::Flip);
    CHECK(bus.framebuffer().frame_number() == before + 1);
    CHECK(bus.framebuffer().flip_error() == false);
}

TEST_CASE("an out-of-range text pointer sets the error bit") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, 0x7FFF'FFF0U);  // beyond VRAM
    argument(bus, 3, 4);
    argument(bus, 4, 0x00FF'FFFFU);
    argument(bus, 5, 0);
    command(bus, GraphicsDevice::Op::DrawText);
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);

    (void)bus.write32(kGraphicsBase + GraphicsDevice::StatusRegister,
                      GraphicsDevice::StatusError);
    CHECK((status(bus) & GraphicsDevice::StatusError) == 0);
}

TEST_CASE("an unknown command sets the error bit") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    command(bus, static_cast<GraphicsDevice::Op>(99));
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
}

TEST_CASE("a strided copy blits between surfaces") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    constexpr std::uint32_t kSource = 0x0012'0000U;
    argument(bus, 0, kSource);
    argument(bus, 1, 4);
    argument(bus, 2, 4);
    argument(bus, 3, 16);  // surface stride in bytes
    command(bus, GraphicsDevice::Op::SetSurface);
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, 4);
    argument(bus, 3, 4);
    argument(bus, 4, 0x00AB'CDEFU);
    command(bus, GraphicsDevice::Op::FillRect);

    argument(bus, 0, 0);       // screen surface
    argument(bus, 1, 800);
    argument(bus, 2, 600);
    argument(bus, 3, 3200);
    command(bus, GraphicsDevice::Op::SetSurface);
    argument(bus, 0, kSource);  // source offset
    argument(bus, 1, 16);       // source stride
    argument(bus, 2, 10);       // destination x
    argument(bus, 3, 10);       // destination y
    argument(bus, 4, 4);        // width
    argument(bus, 5, 4);        // height
    command(bus, GraphicsDevice::Op::CopyRectStrided);
    CHECK(pixel(bus.framebuffer(), 10, 10) == 0x00AB'CDEFU);
    CHECK(pixel(bus.framebuffer(), 13, 13) == 0x00AB'CDEFU);
    CHECK(pixel(bus.framebuffer(), 9, 9) == 0);
}

TEST_CASE("set surface routes drawing into a vram region") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    constexpr std::uint32_t kSurface = 0x0010'0000U;  // 1 MiB into VRAM
    argument(bus, 0, kSurface);
    argument(bus, 1, 16);  // width
    argument(bus, 2, 16);  // height
    argument(bus, 3, 64);  // stride in bytes
    command(bus, GraphicsDevice::Op::SetSurface);
    CHECK((status(bus) & GraphicsDevice::StatusError) == 0);

    argument(bus, 0, 2);
    argument(bus, 1, 2);
    argument(bus, 2, 4);
    argument(bus, 3, 4);
    argument(bus, 4, 0x0000'00FFU);
    command(bus, GraphicsDevice::Op::FillRect);

    const std::vector<std::uint8_t>& vram = bus.framebuffer().vram();
    const std::size_t inside = kSurface + 2 * 64 + 2 * 4;
    CHECK((static_cast<std::uint32_t>(vram[inside]) |
           (static_cast<std::uint32_t>(vram[inside + 1]) << 8) |
           (static_cast<std::uint32_t>(vram[inside + 2]) << 16)) == 0x0000'00FFU);
    // The screen surface was not touched.
    CHECK(pixel(bus.framebuffer(), 2, 2) == 0);
}

TEST_CASE("set surface rejects a width whose byte stride overflows 32 bits") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 0);           // offset
    argument(bus, 1, 0x4000'0000U); // width: width * 4 wraps to 0
    argument(bus, 2, 1);           // height
    argument(bus, 3, 0);           // stride
    command(bus, GraphicsDevice::Op::SetSurface);
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);

    (void)bus.write32(kGraphicsBase + GraphicsDevice::StatusRegister,
                      GraphicsDevice::StatusError);
    // COPY_RECT_STRIDED uses the same width * 4 source-stride rule.
    argument(bus, 0, 0);            // source
    argument(bus, 1, 0);            // source stride
    argument(bus, 2, 0);            // destination x
    argument(bus, 3, 0);            // destination y
    argument(bus, 4, 0x4000'0000U); // width
    argument(bus, 5, 1);            // height
    command(bus, GraphicsDevice::Op::CopyRectStrided);
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
}

TEST_CASE("draw line rejects an extreme span instead of iterating it") {
    {
        DeviceBus bus;
        set_mode(bus, 800, 600);
        argument(bus, 0, 0);
        argument(bus, 1, 0);
        argument(bus, 2, 0x7FFF'FFFFU); // |dx| = 2^31-1
        argument(bus, 3, 0);
        argument(bus, 4, 0x0000'00FFU);
        command(bus, GraphicsDevice::Op::DrawLine);
        CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
    }
    {
        DeviceBus bus;
        set_mode(bus, 800, 600);
        argument(bus, 0, 0x8000'0000U); // INT_MIN
        argument(bus, 1, 0);
        argument(bus, 2, 0x7FFF'FFFFU); // INT_MAX: x1 - x0 overflows int
        argument(bus, 3, 0);
        argument(bus, 4, 0x0000'00FFU);
        command(bus, GraphicsDevice::Op::DrawLine);
        CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
    }
}

TEST_CASE("draw line still draws and clips an ordinary segment") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    argument(bus, 0, 0xFFFF'FFF6U); // -10
    argument(bus, 1, 2);
    argument(bus, 2, 20);
    argument(bus, 3, 2);
    argument(bus, 4, 0x0000'00FFU);
    command(bus, GraphicsDevice::Op::DrawLine);
    CHECK((status(bus) & GraphicsDevice::StatusError) == 0);
    CHECK(pixel(bus.framebuffer(), 0, 2) == 0x0000'00FFU);
    CHECK(pixel(bus.framebuffer(), 1, 2) == 0x0000'00FFU);
    CHECK(pixel(bus.framebuffer(), 20, 2) == 0x0000'00FFU);
}

TEST_CASE("draw text rejects an origin that would wrap around the u32 range") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    constexpr std::uint32_t kTextAddress = 0x0010'0000U;
    bus.framebuffer().vram()[kTextAddress] = 'A';

    // x + index * cell width and y + line used to wrap to 0, putting pixels at
    // the top-left corner instead of leaving the off-screen text out of bounds.
    argument(bus, 0, 0xFFFF'FFFFU); // x
    argument(bus, 1, 0);            // y
    argument(bus, 2, kTextAddress);
    argument(bus, 3, 1);            // length
    argument(bus, 4, 0x00FF'FFFFU); // foreground
    argument(bus, 5, 0);
    command(bus, GraphicsDevice::Op::DrawText);

    argument(bus, 0, 0);            // x
    argument(bus, 1, 0xFFFF'FFFFU); // y
    command(bus, GraphicsDevice::Op::DrawText);

    for (int y = 0; y < 20; ++y) {
        for (int x = 0; x < 10; ++x) {
            CHECK(pixel(bus.framebuffer(), x, y) == 0);
        }
    }
}

TEST_CASE("draw text rejects a length that would iterate the whole vram") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    const std::uint32_t vram_size =
        static_cast<std::uint32_t>(bus.framebuffer().vram().size());
    argument(bus, 0, 0);            // x
    argument(bus, 1, 0);            // y
    argument(bus, 2, 0);            // text pointer: the old pointer check accepted it
    argument(bus, 3, vram_size);    // 32 MiB length: 32 MiB * 200 pixel steps
    argument(bus, 4, 0x00FF'FFFFU); // foreground
    argument(bus, 5, 0);
    command(bus, GraphicsDevice::Op::DrawText);
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
}

TEST_CASE("draw text accepts a length at the cap and rejects one past it") {
    DeviceBus bus;
    set_mode(bus, 800, 600);
    constexpr std::uint32_t kTextAddress = 0x0010'0000U;
    argument(bus, 0, 0);
    argument(bus, 1, 0);
    argument(bus, 2, kTextAddress);
    argument(bus, 3, 4096); // the documented cap still draws
    argument(bus, 4, 0x00FF'FFFFU);
    argument(bus, 5, 0);
    command(bus, GraphicsDevice::Op::DrawText);
    CHECK((status(bus) & GraphicsDevice::StatusError) == 0);

    (void)bus.write32(kGraphicsBase + GraphicsDevice::StatusRegister,
                      GraphicsDevice::StatusError);
    argument(bus, 3, 4097);
    command(bus, GraphicsDevice::Op::DrawText);
    CHECK((status(bus) & GraphicsDevice::StatusError) != 0);
}
