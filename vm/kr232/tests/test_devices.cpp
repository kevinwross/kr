#include "harness.h"

#include <kr232/devices.h>
#include <kr232/machine.h>

#include <cstdint>

using kr232::DeviceResult;
using kr232::Devices;

namespace {

// A device access is a 32-bit word at a 4-byte offset; this helper writes that
// exact shape so the tests below read as register operations.
DeviceResult read_register(Devices& devices, std::uint32_t page, std::uint32_t offset,
                           std::uint32_t& value) {
    return devices.read(Devices::kBase + page * Devices::kPageSize + offset, 4, value);
}

DeviceResult write_register(Devices& devices, std::uint32_t page, std::uint32_t offset,
                            std::uint32_t value) {
    return devices.write(Devices::kBase + page * Devices::kPageSize + offset, 4, value);
}

}  // namespace

TEST_CASE(all_eight_populated_pages_answer_their_id) {
    Devices devices;
    const unsigned pages[] = {0, 2, 4, 6, 8, 9, 10, 11};
    const std::uint32_t ids[] = {0x544D5231u, 0x434F4E31u, 0x46425231u, 0x4B424431u,
                                 0x5445524Du, 0x47504831u, 0x53595331u, 0x424C5431u};
    for (unsigned i = 0; i < 8; ++i) {
        std::uint32_t value = 0;
        CHECK(read_register(devices, pages[i], Devices::kIdOffset, value) == DeviceResult::Ok);
        CHECK(value == ids[i]);
    }
}

TEST_CASE(a_reserved_page_and_an_undefined_offset_are_address_errors) {
    Devices devices;
    std::uint32_t value = 0;
    CHECK(read_register(devices, 12, 0x00, value) == DeviceResult::Reserved);
    CHECK(read_register(devices, 3, 0x00, value) == DeviceResult::Reserved);
    // Page 1 is the block device now: its ID is the populated-page contract.
    CHECK(read_register(devices, 1, Devices::kIdOffset, value) == DeviceResult::Ok);
    CHECK(value == 0x424C4B31u);
    CHECK(read_register(devices, 0, 0x20, value) == DeviceResult::Undefined);
    CHECK(write_register(devices, 0, 0x20, 1) == DeviceResult::Undefined);
}

TEST_CASE(a_device_access_that_is_not_a_word_at_a_word_offset_is_misshaped) {
    Devices devices;
    std::uint32_t value = 0;
    CHECK(devices.read(Devices::kBase + 0x3C, 2, value) == DeviceResult::MisShaped);
    CHECK(devices.read(Devices::kBase + 0x3E, 4, value) == DeviceResult::MisShaped);
}

TEST_CASE(the_timer_counts_down_and_sets_pending) {
    Devices devices;
    CHECK(write_register(devices, 0, 0x04, 3) == DeviceResult::Ok);  // RELOAD also loads COUNT
    CHECK(write_register(devices, 0, 0x00, 1) == DeviceResult::Ok);  // enable, not periodic

    std::uint32_t count = 0;
    CHECK(read_register(devices, 0, 0x08, count) == DeviceResult::Ok);
    CHECK(count == 3);

    devices.tick(1);
    devices.tick(2);
    CHECK(read_register(devices, 0, 0x08, count) == DeviceResult::Ok);
    CHECK(count == 1);

    devices.tick(3);
    std::uint32_t status = 0;
    CHECK(read_register(devices, 0, 0x0C, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);  // PENDING
    CHECK(read_register(devices, 0, 0x08, count) == DeviceResult::Ok);
    CHECK(count == 0);
    std::uint32_t control = 0;
    CHECK(read_register(devices, 0, 0x00, control) == DeviceResult::Ok);
    CHECK((control & 1u) == 0);  // one-shot clears the enable

    // Writing 1 to STATUS clears PENDING.
    CHECK(write_register(devices, 0, 0x0C, 1) == DeviceResult::Ok);
    CHECK(read_register(devices, 0, 0x0C, status) == DeviceResult::Ok);
    CHECK((status & 1u) == 0);
}

TEST_CASE(a_periodic_timer_reloads_itself) {
    Devices devices;
    CHECK(write_register(devices, 0, 0x04, 2) == DeviceResult::Ok);
    CHECK(write_register(devices, 0, 0x00, 3) == DeviceResult::Ok);  // enable | periodic
    for (std::uint64_t cycle = 1; cycle <= 5; ++cycle) {
        devices.tick(cycle);
    }
    std::uint32_t count = 0;
    CHECK(read_register(devices, 0, 0x08, count) == DeviceResult::Ok);
    CHECK(count == 1);
}

TEST_CASE(the_system_page_reports_the_cycle_counter_and_requests_a_halt) {
    kr232::Machine machine(0x10000);
    // The machine starts at the reset word (0 here), so give it an instruction
    // and a stack inside the short machine: the reset SP is at the top of RAM.
    (void)machine.memory().write8(0x1000, 0x71);
    machine.set_sp(0x8000);
    machine.set_pc(0x1000);
    for (int i = 0; i < 3; ++i) {
        (void)machine.step();
    }
    Devices& devices = machine.devices();
    std::uint32_t low = 0;
    CHECK(read_register(devices, 10, 0x08, low) == DeviceResult::Ok);
    CHECK(low == 3);

    CHECK(write_register(devices, 10, 0x00, 1) == DeviceResult::Ok);  // HALT
    CHECK(devices.halt_requested());
    (void)machine.step();  // the write itself is an instruction; it retires
    CHECK(machine.halted());
}

TEST_CASE(the_console_streams_one_byte_each_way) {
    Devices devices;
    CHECK(write_register(devices, 2, 0x00, 'A') == DeviceResult::Ok);  // OUT
    std::uint8_t byte = 0;
    CHECK(devices.console_pop_output(byte));
    CHECK(byte == 'A');

    std::uint32_t status = 0;
    CHECK(read_register(devices, 2, 0x08, status) == DeviceResult::Ok);
    CHECK((status & 0x2u) != 0);  // TX_READY is always set
    CHECK((status & 0x1u) == 0);  // nothing to read yet

    CHECK(devices.console_push_input('Z'));
    CHECK(read_register(devices, 2, 0x08, status) == DeviceResult::Ok);
    CHECK((status & 0x1u) != 0);

    std::uint32_t value = 0;
    CHECK(read_register(devices, 2, 0x04, value) == DeviceResult::Ok);  // IN
    CHECK(value == 'Z');
    CHECK(read_register(devices, 2, 0x04, value) == DeviceResult::Ok);
    CHECK(value == 0xFFFFFFFFu);  // empty
}

TEST_CASE(a_console_overrun_is_sticky_until_written) {
    Devices devices;
    for (std::size_t i = 0; i < Devices::kConsoleQueue; ++i) {
        CHECK(devices.console_push_input(static_cast<std::uint8_t>('a' + i)));
    }
    CHECK(!devices.console_push_input('!'));  // the arrival is dropped

    std::uint32_t status = 0;
    CHECK(read_register(devices, 2, 0x08, status) == DeviceResult::Ok);
    CHECK((status & 0x4u) != 0);  // OVERRUN

    CHECK(write_register(devices, 2, 0x08, 1) == DeviceResult::Ok);
    CHECK(read_register(devices, 2, 0x08, status) == DeviceResult::Ok);
    CHECK((status & 0x4u) == 0);
}

TEST_CASE(the_console_output_and_input_registers_are_one_directional) {
    Devices devices;
    std::uint32_t value = 1;
    CHECK(read_register(devices, 2, 0x00, value) == DeviceResult::Ok);  // OUT reads as zero
    CHECK(value == 0);
    CHECK(write_register(devices, 2, 0x04, 'x') == DeviceResult::Ok);  // IN writes are ignored
    std::uint8_t byte = 0;
    CHECK(!devices.console_pop_output(byte));
}

TEST_CASE(the_keyboard_fifo_reports_availability_and_count) {
    Devices devices;
    const std::uint32_t event = ('a') | (0x1u << 8) | (0x1Eu << 16) | (0x1u << 24);
    CHECK(devices.keyboard_push_event(event));

    std::uint32_t status = 0;
    CHECK(read_register(devices, 6, 0x04, status) == DeviceResult::Ok);
    CHECK((status & 0x1u) != 0);                       // AVAILABLE
    CHECK(((status >> 8) & 0xFFu) == 1);               // count
    std::uint32_t value = 0;
    CHECK(read_register(devices, 6, 0x00, value) == DeviceResult::Ok);
    CHECK(value == event);
    CHECK(read_register(devices, 6, 0x00, value) == DeviceResult::Ok);
    CHECK(value == 0xFFFFFFFFu);  // empty FIFO
    CHECK(read_register(devices, 6, 0x04, status) == DeviceResult::Ok);
    CHECK((status & 0x1u) == 0);
}

TEST_CASE(the_keyboard_fifo_drops_the_sixty_fifth_event_and_says_so) {
    Devices devices;
    for (std::size_t i = 0; i < Devices::kKeyboardFifo; ++i) {
        CHECK(devices.keyboard_push_event(static_cast<std::uint32_t>(i)));
    }
    CHECK(!devices.keyboard_push_event(0xDEADBEEFu));

    std::uint32_t status = 0;
    CHECK(read_register(devices, 6, 0x04, status) == DeviceResult::Ok);
    CHECK((status & 0x2u) != 0);  // OVERRUN
    CHECK(write_register(devices, 6, 0x04, 1) == DeviceResult::Ok);
    CHECK(read_register(devices, 6, 0x04, status) == DeviceResult::Ok);
    CHECK((status & 0x2u) == 0);
    std::uint32_t value = 0;
    CHECK(read_register(devices, 6, 0x00, value) == DeviceResult::Ok);
    CHECK(value == 0);  // the oldest event, not the dropped one
}

TEST_CASE(the_framebuffer_resets_to_800_by_600_with_back_above_it) {
    Devices devices;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    std::uint32_t back = 0;
    CHECK(read_register(devices, 4, 0x04, width) == DeviceResult::Ok);
    CHECK(read_register(devices, 4, 0x08, height) == DeviceResult::Ok);
    CHECK(read_register(devices, 4, 0x0C, stride) == DeviceResult::Ok);
    CHECK(read_register(devices, 4, 0x18, back) == DeviceResult::Ok);
    CHECK(width == 800);
    CHECK(height == 600);
    CHECK(stride == 3200);
    CHECK(back == 0x001E0000u);

    std::uint32_t status = 0;
    CHECK(read_register(devices, 4, 0x1C, status) == DeviceResult::Ok);
    CHECK((status & 0x1u) == 0);       // nothing committed yet
    CHECK((status & 0x2u) != 0);       // the default mode is valid
}

TEST_CASE(a_width_write_sets_the_stride_and_an_invalid_width_is_ignored) {
    Devices devices;
    CHECK(write_register(devices, 4, 0x04, 1024) == DeviceResult::Ok);
    std::uint32_t stride = 0;
    CHECK(read_register(devices, 4, 0x0C, stride) == DeviceResult::Ok);
    CHECK(stride == 4096);

    CHECK(write_register(devices, 4, 0x04, 0) == DeviceResult::Ok);  // out of range
    std::uint32_t width = 0;
    CHECK(read_register(devices, 4, 0x04, width) == DeviceResult::Ok);
    CHECK(width == 1024);
    CHECK(read_register(devices, 4, 0x0C, stride) == DeviceResult::Ok);
    CHECK(stride == 4096);
}

TEST_CASE(a_flip_commits_the_back_surface_swaps_them_and_counts_the_frame) {
    Devices devices;
    CHECK(write_register(devices, 4, 0x00, 1) == DeviceResult::Ok);  // enable
    CHECK(write_register(devices, 4, 0x18, 0x00200000) == DeviceResult::Ok);  // BACK
    CHECK(write_register(devices, 4, 0x20, 1) == DeviceResult::Ok);  // FLIP

    const Devices::Frame frame = devices.committed_frame();
    CHECK(frame.enabled);
    CHECK(frame.offset == 0x00200000u);  // the surface just drawn
    CHECK(frame.number == 1);
    CHECK(frame.width == 800);
    CHECK(frame.height == 600);

    std::uint32_t front = 0;
    std::uint32_t back = 0;
    CHECK(read_register(devices, 4, 0x14, front) == DeviceResult::Ok);
    CHECK(read_register(devices, 4, 0x18, back) == DeviceResult::Ok);
    CHECK(front == 0x00200000u);
    CHECK(back == 0);  // the two swapped

    std::uint32_t status = 0;
    CHECK(read_register(devices, 4, 0x1C, status) == DeviceResult::Ok);
    CHECK((status & 0x1u) != 0);  // committed enable
}

TEST_CASE(a_flip_that_fails_sets_the_error_and_changes_nothing) {
    Devices devices;
    CHECK(write_register(devices, 4, 0x08, 1081) == DeviceResult::Ok);  // rejected at write
    // Make the bundle invalid in a way a register write cannot refuse: an
    // offset whose surface would run past the aperture.
    CHECK(write_register(devices, 4, 0x18, 0x01FFFFFC) == DeviceResult::Ok);
    CHECK(write_register(devices, 4, 0x20, 1) == DeviceResult::Ok);  // FLIP must fail

    std::uint32_t status = 0;
    CHECK(read_register(devices, 4, 0x1C, status) == DeviceResult::Ok);
    CHECK((status & 0x4u) != 0);  // FLIP_ERROR
    CHECK((status & 0x2u) == 0);  // and MODE_OK says why
    CHECK(devices.committed_frame().number == 0);

    CHECK(write_register(devices, 4, 0x1C, 4) == DeviceResult::Ok);  // clear the error
    CHECK(read_register(devices, 4, 0x1C, status) == DeviceResult::Ok);
    CHECK((status & 0x4u) == 0);
}

TEST_CASE(the_aperture_is_byte_addressable_and_little_endian) {
    Devices devices;
    CHECK(devices.aperture_write(Devices::kApertureBase + 0x10, 4, 0x00112233u));
    std::uint32_t word = 0;
    CHECK(devices.aperture_read(Devices::kApertureBase + 0x10, 4, word));
    CHECK(word == 0x00112233u);
    std::uint32_t byte = 0;
    CHECK(devices.aperture_read(Devices::kApertureBase + 0x10, 1, byte));
    CHECK(byte == 0x33u);  // B first: XRGB8888 stores B, G, R, 0
    CHECK(devices.aperture_read(Devices::kApertureBase + 0x12, 1, byte));
    CHECK(byte == 0x11u);
    CHECK(!devices.aperture_read(Devices::kApertureBase + Devices::kApertureSize - 2, 4, word));
    CHECK(devices.frame_bytes() != nullptr);
}

namespace {

// Submits one graphics command: registers, then the doorbell.
void submit(Devices& devices, std::uint32_t op, std::initializer_list<std::uint32_t> args) {
    CHECK(write_register(devices, 9, 0x00, op) == DeviceResult::Ok);
    std::uint32_t offset = 0x04;
    for (const std::uint32_t arg : args) {
        CHECK(write_register(devices, 9, offset, arg) == DeviceResult::Ok);
        offset += 4;
    }
    CHECK(write_register(devices, 9, 0x24, 1) == DeviceResult::Ok);
}

std::uint32_t pixel(Devices& devices, std::uint32_t offset) {
    std::uint32_t value = 0;
    (void)devices.aperture_read(Devices::kApertureBase + offset, 4, value);
    return value;
}

void write_pixel(Devices& devices, std::uint32_t offset, std::uint32_t colour) {
    CHECK(devices.aperture_write(Devices::kApertureBase + offset, 4, colour));
}

std::uint32_t graphics_status(Devices& devices) {
    std::uint32_t status = 0;
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    return status;
}

// Distinct word per pixel so a negative test can prove the destination and the
// row beyond it were not touched.
void paint_aperture(Devices& devices, std::uint32_t offset, std::uint32_t words) {
    for (std::uint32_t i = 0; i < words; ++i) {
        CHECK(devices.aperture_write(Devices::kApertureBase + offset + i * 4u, 4,
                                     0xCAFE0000u + i));
    }
}

void check_aperture_is_painted(Devices& devices, std::uint32_t offset,
                               std::uint32_t words) {
    for (std::uint32_t i = 0; i < words; ++i) {
        std::uint32_t word = 0;
        CHECK(devices.aperture_read(Devices::kApertureBase + offset + i * 4u, 4, word));
        CHECK(word == 0xCAFE0000u + i);
    }
}

}  // namespace

TEST_CASE(fill_rect_draws_inside_the_selected_surface) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});        // SET_SURFACE: 4x2 at 0
    devices.run_graphics(ram);
    CHECK(devices.target_surface().width == 4);
    submit(devices, 3, {1, 0, 2, 1, 0x00FF0000u});  // FILL_RECT
    devices.run_graphics(ram);
    CHECK(pixel(devices, 0) == 0);            // x = 0 untouched
    CHECK(pixel(devices, 4) == 0x00FF0000u);  // x = 1
    CHECK(pixel(devices, 8) == 0x00FF0000u);  // x = 2
    CHECK(pixel(devices, 12) == 0);
    std::uint32_t status = 0;
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    CHECK((status & 1u) == 0);  // no error
}

TEST_CASE(a_rectangle_that_leaves_the_surface_is_clamped_not_rejected) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});
    devices.run_graphics(ram);
    submit(devices, 3, {3, 1, 10, 10, 0x0000FF00u});  // starts in, runs out
    devices.run_graphics(ram);
    std::uint32_t status = 0;
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    CHECK((status & 1u) == 0);  // succeeds
    CHECK(pixel(devices, 3 * 4 + 16) == 0x0000FF00u);  // the one pixel that fits
}

TEST_CASE(an_invalid_surface_and_an_unknown_command_set_the_sticky_error) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 8});  // stride below width*4
    devices.run_graphics(ram);
    std::uint32_t status = 0;
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);  // ERROR
    CHECK(devices.target_surface().width == 800);  // the default target is unchanged

    CHECK(write_register(devices, 9, 0x28, 1) == DeviceResult::Ok);  // clear
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    CHECK((status & 1u) == 0);

    submit(devices, 77, {});  // reserved opcode
    devices.run_graphics(ram);
    CHECK(read_register(devices, 9, 0x28, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);
}

TEST_CASE(the_flip_command_commits_a_frame) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 7, {});  // FLIP
    devices.run_graphics(ram);
    CHECK(devices.committed_frame().number == 1);
    CHECK(devices.committed_frame().offset == 0x001E0000u);  // the default BACK
}

TEST_CASE(upload_copies_rows_from_guest_ram_into_the_surface) {
    Devices devices;
    kr232::Memory ram(0x10000);
    (void)ram.write32(0x2000, 0x00000011u);
    (void)ram.write32(0x2004, 0x00000022u);
    submit(devices, 8, {0, 2, 1, 8});                  // SET_SURFACE: 2x1 at 0
    devices.run_graphics(ram);
    submit(devices, 10, {0x2000, 0, 2, 1, 8});         // UPLOAD
    devices.run_graphics(ram);
    CHECK(pixel(devices, 0) == 0x00000011u);
    CHECK(pixel(devices, 4) == 0x00000022u);
}

TEST_CASE(upload_zero_destination_targets_the_current_back_surface) {
    Devices devices;
    kr232::Memory ram(0x10000);
    (void)ram.write32(0x2000, 0x00112233u);
    submit(devices, 10, {0x2000, 0, 1, 1, 4});  // UPLOAD: offset 0 means target base
    devices.run_graphics(ram);
    CHECK(pixel(devices, 0) == 0);                 // the default FRONT is untouched
    CHECK(pixel(devices, 0x001E0000u) == 0x00112233u);  // default BACK received it
    submit(devices, 7, {});                         // FLIP presents that BACK
    devices.run_graphics(ram);
    CHECK(devices.committed_frame().offset == 0x001E0000u);
}

TEST_CASE(upload_rejects_a_wrapped_width_and_leaves_the_target_untouched) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // w * 4u wraps to 8 in 32 bits, which the old stride check accepted. The
    // per-pixel writes would then run off the end of the 32 MiB VRAM vector.
    submit(devices, 10, {0x2000, 0, 0x40000002u, 1, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);  // ERROR
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(upload_rejects_a_width_wider_than_the_target_stride) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});  // 4x2 target at 0, stride 16
    devices.run_graphics(ram);
    paint_aperture(devices, 0, 16);
    // w = 5 needs 20 bytes, but the row is 16; x = 4 would spill into the next row.
    submit(devices, 10, {0x2000, 0, 5, 1, 20});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0, 16);
}

TEST_CASE(upload_rejects_a_destination_rectangle_that_leaves_the_target) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});  // 4x2 target at 0, stride 16
    devices.run_graphics(ram);
    paint_aperture(devices, 0, 16);
    // Three rows on a two-row target: row 2 would land past the surface end.
    submit(devices, 10, {0x2000, 0, 4, 3, 16});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0, 16);
}

TEST_CASE(upload_rejects_a_destination_rectangle_that_leaves_the_row) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});  // 4x2 target at 0, stride 16
    devices.run_graphics(ram);
    paint_aperture(devices, 0, 16);
    // x = 3 is inside the 4-pixel row, but two pixels from there cross its end.
    submit(devices, 10, {0x2000, 12, 2, 1, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0, 16);
}

TEST_CASE(upload_places_a_nonzero_destination_inside_the_target_surface) {
    Devices devices;
    kr232::Memory ram(0x10000);
    (void)ram.write32(0x2000, 0x00112233u);
    (void)ram.write32(0x2004, 0x00445566u);
    submit(devices, 8, {0, 4, 2, 16});  // 4x2 target at 0, stride 16
    devices.run_graphics(ram);
    // Destination 4 is the start of pixel column 1 in row 0.
    submit(devices, 10, {0x2000, 4, 2, 1, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0) == 0);
    CHECK(pixel(devices, 4) == 0x00112233u);
    CHECK(pixel(devices, 8) == 0x00445566u);
    CHECK(pixel(devices, 12) == 0);
}

TEST_CASE(upload_whose_source_leaves_ram_is_rejected_before_any_pixel_is_written) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 2, 2, 8});  // 2x2 target at 0, stride 8
    devices.run_graphics(ram);
    paint_aperture(devices, 0, 8);
    (void)ram.write32(0xFFF8, 0x11u);
    (void)ram.write32(0xFFFC, 0x22u);
    // Row 0 is in RAM; row 1 starts at 0x10000, one past its end.
    submit(devices, 10, {0xFFF8, 0, 2, 2, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0, 8);
}

TEST_CASE(upload_rejects_zero_width_even_with_a_huge_height) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // w = 0 used to leave the outer h loop running four billion times.
    submit(devices, 10, {0x2000, 0, 0, 0xFFFFFFFFu, 0});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(upload_rejects_zero_height) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0, 4, 2, 16});  // 4x2 target at 0, stride 16
    devices.run_graphics(ram);
    paint_aperture(devices, 0, 16);
    // A zero-height upload is refused like a zero-sized SET_SURFACE.
    submit(devices, 10, {0x2000, 0, 2, 0, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0, 16);
}

TEST_CASE(upload_rejects_a_destination_that_leaves_the_aperture) {
    Devices devices;
    kr232::Memory ram(0x10000);
    // An unvalidated BACK register can name the aperture's last word; the default
    // surface's own width and height still fit, but a two-pixel upload does not.
    CHECK(write_register(devices, 4, 0x18, 0x01FFFFFC) == DeviceResult::Ok);  // BACK
    paint_aperture(devices, 0x01FFFFFCu, 1);
    submit(devices, 10, {0x2000, 0, 2, 1, 8});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x01FFFFFCu, 1);
}

TEST_CASE(copy_rect_strided_rejects_a_wrapped_width_without_allocating) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // w * 4u wraps to 0x400. The old check let it through and requested a 4 GiB
    // scratch vector before the unchecked read.
    submit(devices, 9, {0, 0x400, 0, 0, 0x40000100u, 1});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(copy_rect_strided_rejects_huge_dimensions_before_allocating) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // The width alone needs 8 GiB of scratch pixels; the dimensions must be
    // refused before the vector is constructed.
    submit(devices, 9, {0, 0, 0, 0, 0x80000000u, 0x80000000u});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(copy_rect_strided_rejects_zero_width_even_with_a_huge_height) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // w = 0 used to leave the outer h loop running four billion times.
    submit(devices, 9, {0, 0, 0, 0, 0, 0xFFFFFFFFu});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(copy_rect_strided_rejects_zero_height) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // Stride and width are valid on their own; h = 0 is still a refusal.
    submit(devices, 9, {0, 8, 0, 0, 2, 0});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(copy_rect_strided_rejects_a_source_span_that_leaves_the_aperture) {
    Devices devices;
    kr232::Memory ram(0x10000);
    paint_aperture(devices, 0x001E0000u, 8);
    // Two 8-byte rows from the last 8 bytes of the aperture: row 1 is outside.
    submit(devices, 9, {Devices::kApertureSize - 8u, 8, 0, 0, 2, 2});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x001E0000u, 8);
}

TEST_CASE(copy_rect_strided_reads_the_last_pixel_of_the_aperture) {
    Devices devices;
    kr232::Memory ram(0x10000);
    CHECK(devices.aperture_write(Devices::kApertureBase + Devices::kApertureSize - 4u, 4,
                                 0x00ABCDEFu));
    submit(devices, 9, {Devices::kApertureSize - 4u, 4, 0, 0, 1, 1});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x001E0000u) == 0x00ABCDEFu);
}

TEST_CASE(copy_rect_moves_a_rectangle_from_an_absolute_source_offset) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 2, 16});  // 4x2 target at aperture 0x2000
    devices.run_graphics(ram);
    paint_aperture(devices, 0x2000, 8);
    write_pixel(devices, 0x1000, 0x00112233u);
    write_pixel(devices, 0x1004, 0x00445566u);
    write_pixel(devices, 0x1010, 0x00778899u);
    write_pixel(devices, 0x1014, 0x00AABBCCu);
    // ARG0 is absolute: the source is at 0x1000, not at 0x2000 + 0x1000.
    submit(devices, 4, {0x1000, 1, 0, 2, 2});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x2004) == 0x00112233u);
    CHECK(pixel(devices, 0x2008) == 0x00445566u);
    CHECK(pixel(devices, 0x2014) == 0x00778899u);
    CHECK(pixel(devices, 0x2018) == 0x00AABBCCu);
    // The rest of the target, and the source, are unchanged.
    CHECK(pixel(devices, 0x2000) == 0xCAFE0000u);
    CHECK(pixel(devices, 0x200C) == 0xCAFE0003u);
    CHECK(pixel(devices, 0x2010) == 0xCAFE0004u);
    CHECK(pixel(devices, 0x201C) == 0xCAFE0007u);
    CHECK(pixel(devices, 0x1000) == 0x00112233u);
    CHECK(pixel(devices, 0x1014) == 0x00AABBCCu);
}

TEST_CASE(copy_rect_clamps_the_destination_to_the_target) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 2, 16});  // 4x2 target at aperture 0x2000
    devices.run_graphics(ram);
    paint_aperture(devices, 0x2000, 8);
    for (std::uint32_t row = 0; row < 2; ++row) {
        for (std::uint32_t column = 0; column < 4; ++column) {
            write_pixel(devices, 0x1000u + row * 16u + column * 4u,
                        0xA0000000u + row * 4u + column);
        }
    }
    // Destination x=3..6, y=1..2: only (3,1) lies inside the 4x2 target.
    submit(devices, 4, {0x1000, 3, 1, 4, 2});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x201C) == 0xA0000000u);  // (3,1) reads source (0,0)
    for (std::uint32_t i = 0; i < 8; ++i) {
        if (i == 7) {
            continue;
        }
        CHECK(pixel(devices, 0x2000u + i * 4u) == 0xCAFE0000u + i);
    }
}

TEST_CASE(copy_rect_clamps_the_destination_to_the_clip) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 2, 16});  // 4x2 target at aperture 0x2000
    devices.run_graphics(ram);
    paint_aperture(devices, 0x2000, 8);
    for (std::uint32_t row = 0; row < 2; ++row) {
        for (std::uint32_t column = 0; column < 4; ++column) {
            write_pixel(devices, 0x1000u + row * 16u + column * 4u,
                        0xB0000000u + row * 4u + column);
        }
    }
    submit(devices, 1, {2, 0, 2, 1});  // SET_CLIP: columns 2..3, row 0
    devices.run_graphics(ram);
    submit(devices, 4, {0x1000, 0, 0, 4, 2});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x2008) == 0xB0000002u);
    CHECK(pixel(devices, 0x200C) == 0xB0000003u);
    for (std::uint32_t i = 0; i < 8; ++i) {
        if (i == 2 || i == 3) {
            continue;
        }
        CHECK(pixel(devices, 0x2000u + i * 4u) == 0xCAFE0000u + i);
    }
}

TEST_CASE(copy_rect_overlapping_move_reads_the_source_before_writing) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 1, 16});  // 4x1 target at aperture 0x2000
    devices.run_graphics(ram);
    write_pixel(devices, 0x2000, 0x11111111u);
    write_pixel(devices, 0x2004, 0x22222222u);
    write_pixel(devices, 0x2008, 0x33333333u);
    write_pixel(devices, 0x200C, 0x44444444u);
    // Copy columns 0..2 to 1..3: a forward in-place copy would repeat pixel 0.
    submit(devices, 4, {0x2000, 1, 0, 3, 1});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x2000) == 0x11111111u);
    CHECK(pixel(devices, 0x2004) == 0x11111111u);
    CHECK(pixel(devices, 0x2008) == 0x22222222u);
    CHECK(pixel(devices, 0x200C) == 0x33333333u);
}

TEST_CASE(copy_rect_rejects_a_source_span_that_leaves_the_aperture) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 2, 16});  // 4x2 target at aperture 0x2000
    devices.run_graphics(ram);
    paint_aperture(devices, 0x2000, 8);
    const std::uint32_t source = Devices::kApertureSize - 8u;
    write_pixel(devices, source, 0x00DEADBEu);
    // The single clipped destination pixel would read only source[0], but the
    // full 2x2 source rectangle runs past the aperture and must be rejected.
    submit(devices, 4, {source, 3, 1, 2, 2});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) != 0);
    check_aperture_is_painted(devices, 0x2000, 8);
}

TEST_CASE(copy_rect_reads_a_source_ending_at_the_last_aperture_byte) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 1, 16});  // 4x1 target at aperture 0x2000
    devices.run_graphics(ram);
    const std::uint32_t source = Devices::kApertureSize - 4u;
    write_pixel(devices, source, 0x00ABCDEFu);
    submit(devices, 4, {source, 0, 0, 1, 1});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    CHECK(pixel(devices, 0x2000) == 0x00ABCDEFu);
}

TEST_CASE(copy_rect_with_a_zero_dimension_copies_nothing) {
    Devices devices;
    kr232::Memory ram(0x10000);
    submit(devices, 8, {0x2000, 4, 1, 16});  // 4x1 target at aperture 0x2000
    devices.run_graphics(ram);
    paint_aperture(devices, 0x2000, 4);
    // Zero width with a huge height must return at once rather than spin over it.
    submit(devices, 4, {0, 0, 0, 0, 0xFFFFFFFFu});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    check_aperture_is_painted(devices, 0x2000, 4);
    submit(devices, 4, {0, 0, 0, 2, 0});
    devices.run_graphics(ram);
    CHECK((graphics_status(devices) & 1u) == 0);
    check_aperture_is_painted(devices, 0x2000, 4);
}

TEST_CASE(the_terminal_grid_follows_the_committed_mode) {
    Devices devices;
    std::uint32_t status = 0;
    CHECK(read_register(devices, 8, 0x04, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);                 // READY
    CHECK(((status >> 8) & 0xFFu) == 80);      // 800 / 10
    CHECK(((status >> 16) & 0xFFu) == 30);     // 600 / 20
    CHECK(devices.terminal_columns() == 80);
    CHECK(devices.terminal_rows() == 30);
    CHECK(devices.display().cols() == 80);
    CHECK(devices.display().rows() == 30);
}

TEST_CASE(a_committed_mode_change_resizes_the_shared_display) {
    Devices devices;
    CHECK(write_register(devices, 4, 0x04, 640) == DeviceResult::Ok);   // WIDTH
    CHECK(write_register(devices, 4, 0x08, 400) == DeviceResult::Ok);   // HEIGHT
    CHECK(write_register(devices, 4, 0x20, 1) == DeviceResult::Ok);     // FLIP
    CHECK(devices.terminal_columns() == 64);                            // 640 / 10
    CHECK(devices.terminal_rows() == 20);                               // 400 / 20
    CHECK(devices.display().cols() == 64);
    CHECK(devices.display().rows() == 20);
    // The grid was reset and the cursor homed, as a mode change promises.
    CHECK(devices.terminal_cursor_x() == 0);
    CHECK(devices.terminal_cursor_y() == 0);
}

TEST_CASE(a_terminal_write_lands_in_the_shared_display_not_the_console) {
    Devices devices;
    CHECK(write_register(devices, 8, 0x10, 0x1Eu) == DeviceResult::Ok);  // fg 14, bg 1
    CHECK(write_register(devices, 8, 0x00, 'A') == DeviceResult::Ok);

    // The page keeps its palette-index view of the cell ...
    const Devices::Cell cell = devices.terminal_cell(0, 0);
    CHECK(cell.ch == 'A');
    CHECK(cell.fg == 14);
    CHECK(cell.bg == 1);
    CHECK(devices.terminal_cursor_x() == 1);

    // ... and the shared display carries the same cell as XRGB8888. Palette 14 is
    // 0xFFFF55 and palette 1 is 0x0000AA (kr232-devices.md §7.3).
    const krcm::display::Cell& shared = devices.display().cell(0, 0);
    CHECK(shared.code == static_cast<std::uint16_t>('A'));
    CHECK(shared.foreground == 0xFFFFFF55u);
    CHECK(shared.background == 0xFF0000AAu);

    // The console page is the debug serial stream: a display write does not reach it.
    std::uint8_t byte = 0;
    CHECK(!devices.console_pop_output(byte));
}

TEST_CASE(terminal_control_characters_move_the_cursor_and_clear) {
    Devices devices;
    CHECK(write_register(devices, 8, 0x00, 'a') == DeviceResult::Ok);
    CHECK(write_register(devices, 8, 0x00, 0x0D) == DeviceResult::Ok);  // CR
    CHECK(devices.terminal_cursor_x() == 0);
    CHECK(write_register(devices, 8, 0x00, 0x0A) == DeviceResult::Ok);  // LF
    CHECK(devices.terminal_cursor_y() == 1);
    CHECK(write_register(devices, 8, 0x00, 0x09) == DeviceResult::Ok);  // tab
    CHECK(devices.terminal_cursor_x() == 8);
    CHECK(write_register(devices, 8, 0x00, 0x7F) == DeviceResult::Ok);  // ignored
    CHECK(devices.terminal_cursor_x() == 8);
    CHECK(write_register(devices, 8, 0x00, 0x0C) == DeviceResult::Ok);  // form feed
    CHECK(devices.terminal_cell(0, 1).ch == ' ');
    CHECK(devices.terminal_cursor_y() == 0);
    CHECK(write_register(devices, 8, 0x0C, 1) == DeviceResult::Ok);     // COMMAND clear
    CHECK(devices.terminal_cursor_y() == 0);
}

TEST_CASE(the_color_register_recolours_new_text_but_not_existing_cells) {
    Devices devices;
    CHECK(write_register(devices, 8, 0x10, 0x02) == DeviceResult::Ok);  // fg 2 green, bg 0
    CHECK(write_register(devices, 8, 0x00, 'g') == DeviceResult::Ok);
    CHECK(devices.display().cell(0, 0).foreground == 0xFF00AA00u);
    CHECK(write_register(devices, 8, 0x10, 0x0F) == DeviceResult::Ok);  // fg 15 white
    CHECK(write_register(devices, 8, 0x00, 'w') == DeviceResult::Ok);
    CHECK(devices.display().cell(0, 1).foreground == 0xFFFFFFFFu);
    CHECK(devices.display().cell(0, 0).foreground == 0xFF00AA00u);  // unchanged
}

TEST_CASE(the_control_register_hides_and_shows_the_cursor) {
    Devices devices;
    CHECK(devices.display().cursor_visible());
    CHECK(write_register(devices, 8, 0x08, 0) == DeviceResult::Ok);
    CHECK(!devices.display().cursor_visible());
    CHECK(write_register(devices, 8, 0x08, 1) == DeviceResult::Ok);
    CHECK(devices.display().cursor_visible());
    CHECK(write_register(devices, 8, 0x0C, 2) == DeviceResult::Ok);  // full reset
    CHECK(devices.display().foreground() == 0xFFAAAAAAu);            // palette 7
    CHECK(devices.display().background() == 0xFF000000u);            // palette 0
    CHECK(devices.display().cursor_visible());
}

TEST_CASE(a_write_at_the_bottom_row_scrolls_the_grid) {
    Devices devices;
    CHECK(write_register(devices, 8, 0x00, 'q') == DeviceResult::Ok);
    for (int i = 0; i < 31; ++i) {
        CHECK(write_register(devices, 8, 0x00, 0x0A) == DeviceResult::Ok);
    }
    CHECK(devices.terminal_cursor_y() == 29);
    CHECK(devices.terminal_cell(0, 0).ch != 'q');  // the top row scrolled away
}

TEST_CASE(the_blitter_copies_like_memmove) {
    Devices devices;
    kr232::Memory ram(0x10000);
    for (std::uint32_t i = 0; i < 8; ++i) {
        (void)ram.write8(0x2000 + i, static_cast<std::uint8_t>(i + 1));
    }
    CHECK(write_register(devices, 11, 0x00, 0x2000) == DeviceResult::Ok);  // SRC
    CHECK(write_register(devices, 11, 0x04, 0x2002) == DeviceResult::Ok);  // DST, overlapping
    CHECK(write_register(devices, 11, 0x08, 6) == DeviceResult::Ok);       // LEN
    CHECK(write_register(devices, 11, 0x10, 1) == DeviceResult::Ok);       // copy, 1-byte units
    devices.run_blitter(ram);

    std::uint32_t status = 0;
    CHECK(read_register(devices, 11, 0x14, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);  // DONE
    // The six bytes read before any write: 0x2002..0x2007 now hold 1..6, and the
    // two source bytes below the destination are untouched.
    for (std::uint32_t i = 0; i < 6; ++i) {
        std::uint8_t byte = 0;
        CHECK(ram.read8(0x2002 + i, byte) == kr232::Access::Ok);
        CHECK(byte == static_cast<std::uint8_t>(i + 1));
    }
    std::uint8_t first = 0;
    std::uint8_t second = 0;
    CHECK(ram.read8(0x2000, first) == kr232::Access::Ok);
    CHECK(ram.read8(0x2001, second) == kr232::Access::Ok);
    CHECK(first == 1);
    CHECK(second == 2);
}

TEST_CASE(a_fill_writes_the_pattern_by_unit_and_a_trailing_partial_takes_low_bytes) {
    Devices devices;
    kr232::Memory ram(0x10000);
    CHECK(write_register(devices, 11, 0x04, 0x3000) == DeviceResult::Ok);  // DST
    CHECK(write_register(devices, 11, 0x08, 6) == DeviceResult::Ok);       // LEN
    CHECK(write_register(devices, 11, 0x0C, 0x0000AABB) == DeviceResult::Ok);  // VALUE
    CHECK(write_register(devices, 11, 0x10, 1u | 2u | (2u << 2)) == DeviceResult::Ok);
    devices.run_blitter(ram);  // fill, 4-byte units

    const std::uint8_t expected[6] = {0xBB, 0xAA, 0x00, 0x00, 0xBB, 0xAA};
    for (std::uint32_t i = 0; i < 6; ++i) {
        std::uint8_t byte = 0;
        CHECK(ram.read8(0x3000 + i, byte) == kr232::Access::Ok);
        CHECK(byte == expected[i]);
    }
}

TEST_CASE(a_descriptor_that_leaves_the_backed_ranges_sets_error_and_moves_nothing) {
    Devices devices;
    kr232::Memory ram(0x10000);
    (void)ram.write8(0x2000, 0x11);
    CHECK(write_register(devices, 11, 0x00, 0xFFFFF000) == DeviceResult::Ok);  // SRC in the gap
    CHECK(write_register(devices, 11, 0x04, 0x2000) == DeviceResult::Ok);
    CHECK(write_register(devices, 11, 0x08, 4) == DeviceResult::Ok);
    CHECK(write_register(devices, 11, 0x10, 1) == DeviceResult::Ok);
    devices.run_blitter(ram);

    std::uint32_t status = 0;
    CHECK(read_register(devices, 11, 0x14, status) == DeviceResult::Ok);
    CHECK((status & 2u) != 0);  // ERROR
    std::uint8_t byte = 0;
    CHECK(ram.read8(0x2000, byte) == kr232::Access::Ok);
    CHECK(byte == 0x11);  // nothing moved

    CHECK(write_register(devices, 11, 0x14, 2) == DeviceResult::Ok);  // write 1 clears
    CHECK(read_register(devices, 11, 0x14, status) == DeviceResult::Ok);
    CHECK((status & 2u) == 0);
}

TEST_CASE(a_zero_length_blit_succeeds) {
    Devices devices;
    kr232::Memory ram(0x10000);
    CHECK(write_register(devices, 11, 0x08, 0) == DeviceResult::Ok);  // LEN = 0
    CHECK(write_register(devices, 11, 0x10, 1) == DeviceResult::Ok);
    devices.run_blitter(ram);
    std::uint32_t status = 0;
    CHECK(read_register(devices, 11, 0x14, status) == DeviceResult::Ok);
    CHECK((status & 1u) != 0);  // DONE
}
