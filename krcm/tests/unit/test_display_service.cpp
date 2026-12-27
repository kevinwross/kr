#include <cstdint>
#include <cstring>
#include <vector>

#include "doctest.h"
#include "krcm/display/display_service.h"

using krcm::display::Command;
using krcm::display::DisplayMemory;
using krcm::display::DisplayService;
using krcm::display::kButtonLeft;
using krcm::display::kStatusBadArgument;
using krcm::display::kStatusEndOfInput;
using krcm::display::kStatusGridFixed;
using krcm::display::kStatusNotReady;
using krcm::display::kStatusOk;
using krcm::display::kStatusUnknownCommand;
using krcm::display::TextDisplay;

namespace {

// A flat guest memory: the service's canonical-block tests do not need a VM's address map.
class FlatMemory final : public DisplayMemory {
public:
    explicit FlatMemory(std::uint32_t size) : bytes(size, 0) {}
    [[nodiscard]] std::uint32_t size() const override {
        return static_cast<std::uint32_t>(bytes.size());
    }
    [[nodiscard]] bool valid_range(std::uint32_t address,
                                   std::uint32_t length) const override {
        return address <= size() && length <= size() - address;
    }
    bool read(std::uint32_t address, std::uint8_t* destination,
              std::uint32_t length) override {
        if (!valid_range(address, length)) return false;
        std::memcpy(destination, bytes.data() + address, length);
        return true;
    }
    bool write(std::uint32_t address, const std::uint8_t* source,
               std::uint32_t length) override {
        if (!valid_range(address, length)) return false;
        std::memcpy(bytes.data() + address, source, length);
        return true;
    }
    std::vector<std::uint8_t> bytes;
};

// A DisplayMemory that records read() calls. Its read() also enforces the documented
// contract, but the flags let a test prove the service's own guard rejected a bad
// prefill address before read() was reached (FlatMemory's read() would mask that).
class SpyMemory final : public DisplayMemory {
public:
    explicit SpyMemory(std::uint32_t size) : bytes_(size, 0) {}
    [[nodiscard]] std::uint32_t size() const override {
        return static_cast<std::uint32_t>(bytes_.size());
    }
    [[nodiscard]] bool valid_range(std::uint32_t address,
                                   std::uint32_t length) const override {
        return address <= size() && length <= size() - address;
    }
    bool read(std::uint32_t address, std::uint8_t* destination,
              std::uint32_t length) override {
        ++reads;
        if (address > size() || length > size() - address) {
            read_past_end = true;
            return false;
        }
        std::memcpy(destination, bytes_.data() + address, length);
        return true;
    }
    bool write(std::uint32_t address, const std::uint8_t* source,
               std::uint32_t length) override {
        if (!valid_range(address, length)) return false;
        std::memcpy(bytes_.data() + address, source, length);
        return true;
    }

    std::uint32_t reads = 0;
    bool read_past_end = false;

private:
    std::vector<std::uint8_t> bytes_;
};

struct Fixture {
    TextDisplay display;
    FlatMemory memory{0x1000};
    std::uint32_t block[krcm::display::kCanonicalWords] = {};

    std::int32_t call(Command command, std::uint32_t words) {
        return DisplayService::execute(display, memory, command, block, words);
    }
};

}  // namespace

TEST_CASE("the canonical word counts are fixed") {
    CHECK(DisplayService::required_words(Command::Info) == 4);
    CHECK(DisplayService::required_words(Command::Clear) == 0);
    CHECK(DisplayService::required_words(Command::SetColor) == 2);
    CHECK(DisplayService::required_words(Command::GetColor) == 2);
    CHECK(DisplayService::required_words(Command::PutChar) == 1);
    CHECK(DisplayService::required_words(Command::PutString) == 2);
    CHECK(DisplayService::required_words(Command::Cursor) == 3);
    CHECK(DisplayService::required_words(Command::ReadLine) == 2);
    CHECK(DisplayService::required_words(Command::GetKey) == 0);
    CHECK(DisplayService::required_words(Command::GetClick) == 3);
    CHECK(DisplayService::required_words(Command::SetGrid) == 3);
    CHECK(DisplayService::required_words(Command::ClearCells) == 1);
    CHECK(DisplayService::required_words(Command::ClearToEol) == 0);
    CHECK(DisplayService::required_words(Command::GetCursor) == 3);
    CHECK(DisplayService::required_words(Command::ReadLinePrefill) == 3);
    CHECK(DisplayService::required_words(Command::SetViewport) == 4);
    CHECK(DisplayService::required_words(Command::GetViewport) == 4);
    CHECK(DisplayService::required_words(Command::ResetViewport) == 0);
    CHECK(DisplayService::required_words(Command::ChangeColorBg) == 5);
    CHECK(DisplayService::required_words(Command::ChangeColorFg) == 5);
}

TEST_CASE("an unknown command or a wrong block size is a status") {
    Fixture fixture;
    CHECK(fixture.call(static_cast<Command>(20), 0) == kStatusUnknownCommand);
    // An unknown command is -3 whatever word count the direct caller supplies.
    CHECK(fixture.call(static_cast<Command>(20), 2) == kStatusUnknownCommand);
    CHECK(fixture.call(static_cast<Command>(20), 4) == kStatusUnknownCommand);
    CHECK(fixture.call(static_cast<Command>(0xFFFF), 1) == kStatusUnknownCommand);
    CHECK(fixture.call(Command::Info, 3) == kStatusBadArgument);
    CHECK(fixture.call(Command::Clear, 1) == kStatusBadArgument);
    CHECK(fixture.call(Command::GetKey, 1) == kStatusBadArgument);
    CHECK(fixture.call(Command::ChangeColorBg, 4) == kStatusBadArgument);
    CHECK(fixture.call(Command::ChangeColorFg, 6) == kStatusBadArgument);
}

TEST_CASE("INFO answers the abi version and geometry") {
    Fixture fixture;
    CHECK(fixture.call(Command::Info, 4) == kStatusOk);
    CHECK(krcm::display::kAbiVersion == 7);
    CHECK(fixture.block[0] == krcm::display::kAbiVersion);
    CHECK(fixture.block[1] == 30);
    CHECK(fixture.block[2] == 80);
    CHECK(fixture.block[3] == 0);
}

TEST_CASE("colours round-trip through the canonical block") {
    Fixture fixture;
    fixture.block[0] = 0x11223344u;
    fixture.block[1] = 0x55667788u;
    CHECK(fixture.call(Command::SetColor, 2) == kStatusOk);
    CHECK(fixture.display.foreground() == 0x11223344u);
    CHECK(fixture.display.background() == 0x55667788u);
    fixture.block[0] = 0;
    fixture.block[1] = 0;
    CHECK(fixture.call(Command::GetColor, 2) == kStatusOk);
    CHECK(fixture.block[0] == 0x11223344u);
    CHECK(fixture.block[1] == 0x55667788u);
}

TEST_CASE("range colour changes only the requested colour of every cell") {
    Fixture fixture;
    fixture.display.put('A');  // (0, 0): code 'A' in the default colours
    const std::uint32_t fg_before = fixture.display.foreground();
    const std::uint32_t bg_before = fixture.display.background();
    const std::uint16_t cursor_row = fixture.display.cursor_row();
    const std::uint16_t cursor_col = fixture.display.cursor_col();
    const std::uint32_t bg_color = 0xA1B2C3D4u;  // the high byte is stored verbatim
    fixture.block[0] = 0;
    fixture.block[1] = 0;
    fixture.block[2] = 2;
    fixture.block[3] = 2;
    fixture.block[4] = bg_color;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).code == 'A');
    CHECK(fixture.display.cell(0, 0).background == bg_color);
    CHECK(fixture.display.cell(0, 0).foreground == fg_before);
    CHECK(fixture.display.cell(1, 1).code == 0);  // a blank cell inside is recoloured too
    CHECK(fixture.display.cell(1, 1).background == bg_color);
    CHECK(fixture.display.cell(1, 1).foreground == fg_before);
    CHECK(fixture.display.cell(0, 2).background == bg_before);
    CHECK(fixture.display.cell(2, 0).background == bg_before);
    CHECK(fixture.display.foreground() == fg_before);
    CHECK(fixture.display.background() == bg_before);
    CHECK(fixture.display.cursor_row() == cursor_row);
    CHECK(fixture.display.cursor_col() == cursor_col);

    const std::uint32_t fg_color = 0x55667788u;
    fixture.block[4] = fg_color;
    CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).code == 'A');
    CHECK(fixture.display.cell(0, 0).foreground == fg_color);
    CHECK(fixture.display.cell(0, 0).background == bg_color);
    CHECK(fixture.display.cell(1, 1).code == 0);
    CHECK(fixture.display.cell(1, 1).foreground == fg_color);
    CHECK(fixture.display.cell(1, 1).background == bg_color);
    CHECK(fixture.display.cell(0, 2).foreground == fg_before);
    CHECK(fixture.display.cell(2, 0).foreground == fg_before);
}

TEST_CASE("range colour is absolute and ignores the active viewport") {
    Fixture fixture;
    fixture.block[0] = 5;   // active viewport rows 5..14, columns 7..26
    fixture.block[1] = 7;
    fixture.block[2] = 10;
    fixture.block[3] = 20;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);

    // Absolute rows 4..6, columns 6..9: it overlaps the viewport but reaches outside it.
    fixture.block[0] = 4;
    fixture.block[1] = 6;
    fixture.block[2] = 3;
    fixture.block[3] = 4;
    fixture.block[4] = 0x11223344u;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    for (int row = 4; row < 7; ++row) {
        for (int col = 6; col < 10; ++col) {
            CHECK(fixture.display.cell(static_cast<std::uint16_t>(row),
                                       static_cast<std::uint16_t>(col))
                      .background == 0x11223344u);
        }
    }
    CHECK(fixture.display.cell(0, 0).background == 0xFF000000u);
    CHECK(fixture.display.cell(7, 7).background == 0xFF000000u);
    CHECK(fixture.display.cell(4, 5).background == 0xFF000000u);
    CHECK(fixture.display.cell(4, 10).background == 0xFF000000u);
    CHECK(fixture.display.cell(7, 6).background == 0xFF000000u);
    CHECK(fixture.display.viewport().row == 5);
    CHECK(fixture.display.viewport().col == 7);
    CHECK(fixture.display.viewport().rows == 10);
    CHECK(fixture.display.viewport().cols == 20);

    // Clipping is to the full 30x80 grid only: rows 28..31, columns 78..81 clip to
    // rows 28..29 and columns 78..79.
    fixture.block[0] = 28;
    fixture.block[1] = 78;
    fixture.block[2] = 4;
    fixture.block[3] = 4;
    fixture.block[4] = 0x55667788u;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    CHECK(fixture.display.cell(28, 78).background == 0x55667788u);
    CHECK(fixture.display.cell(29, 79).background == 0x55667788u);
    CHECK(fixture.display.cell(27, 78).background == 0xFF000000u);
    CHECK(fixture.display.cell(28, 77).background == 0xFF000000u);

    // Wholly outside the grid, and zero rows or columns, are success no-ops.
    fixture.block[0] = 100;
    fixture.block[1] = 100;
    fixture.block[2] = 2;
    fixture.block[3] = 2;
    fixture.block[4] = 0x00000001u;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    CHECK(fixture.display.cell(29, 79).background == 0x55667788u);
    fixture.block[0] = 0;
    fixture.block[1] = 0;
    fixture.block[2] = 0;
    fixture.block[3] = 4;
    fixture.block[4] = 0x00000003u;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).background == 0xFF000000u);
    CHECK(fixture.display.cell(0, 0).foreground == 0xFFFFFFFFu);
    fixture.block[2] = 4;
    fixture.block[3] = 0;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).background == 0xFF000000u);
    CHECK(fixture.display.cell(0, 0).foreground == 0xFFFFFFFFu);

    // The foreground command uses the same absolute rectangle, ignoring the viewport.
    fixture.block[0] = 2;
    fixture.block[1] = 3;
    fixture.block[2] = 1;
    fixture.block[3] = 2;
    fixture.block[4] = 0x99AABBCCu;
    CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusOk);
    CHECK(fixture.display.cell(2, 3).foreground == 0x99AABBCCu);
    CHECK(fixture.display.cell(2, 4).foreground == 0x99AABBCCu);
    CHECK(fixture.display.cell(2, 2).foreground == 0xFFFFFFFFu);
    CHECK(fixture.display.cell(2, 5).foreground == 0xFFFFFFFFu);
    CHECK(fixture.display.cell(3, 3).foreground == 0xFFFFFFFFu);
    CHECK(fixture.display.viewport().row == 5);
    CHECK(fixture.display.viewport().col == 7);
    CHECK(fixture.display.viewport().rows == 10);
    CHECK(fixture.display.viewport().cols == 20);
}

TEST_CASE("range colour validates 16-bit fields and keeps editor, cursor and queues") {
    Fixture fixture;
    fixture.display.push_key('k');
    fixture.display.push_click(1, 2, kButtonLeft);
    fixture.display.arm_line_editor(16);
    fixture.display.push_text("ab");
    const std::uint32_t fg_before = fixture.display.foreground();
    const std::uint32_t bg_before = fixture.display.background();
    const std::uint16_t cursor_row = fixture.display.cursor_row();
    const std::uint16_t cursor_col = fixture.display.cursor_col();
    const std::uint16_t echo_code = fixture.display.cell(0, 0).code;

    // row, col, rows and cols are 16-bit quantities: an above-0xFFFF field is -1.
    for (std::size_t field = 0; field < 4; ++field) {
        fixture.block[0] = 0;
        fixture.block[1] = 0;
        fixture.block[2] = 1;
        fixture.block[3] = 1;
        fixture.block[4] = 0x00112233u;
        fixture.block[field] = 0x10000u;
        CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusBadArgument);
        CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusBadArgument);
    }
    CHECK(fixture.display.cell(0, 0).background == bg_before);
    CHECK(fixture.display.cell(0, 0).foreground == fg_before);

    // A valid range recolours the echo cells but keeps the editor and its echo codes.
    fixture.block[0] = 0;
    fixture.block[1] = 0;
    fixture.block[2] = 2;
    fixture.block[3] = 2;
    fixture.block[4] = 0x11223344u;
    CHECK(fixture.call(Command::ChangeColorBg, 5) == kStatusOk);
    fixture.block[4] = 0x55667788u;
    CHECK(fixture.call(Command::ChangeColorFg, 5) == kStatusOk);
    CHECK(fixture.display.editor_active());
    CHECK(fixture.display.cell(0, 0).code == echo_code);
    CHECK(fixture.display.cell(0, 1).code == 'b');
    CHECK(fixture.display.cell(0, 0).background == 0x11223344u);
    CHECK(fixture.display.cell(0, 0).foreground == 0x55667788u);
    CHECK(fixture.display.cursor_row() == cursor_row);
    CHECK(fixture.display.cursor_col() == cursor_col);
    CHECK(fixture.display.foreground() == fg_before);
    CHECK(fixture.display.background() == bg_before);

    // The key and click queues are untouched by range colours.
    CHECK(fixture.call(Command::GetKey, 0) == 'k');
    CHECK(fixture.call(Command::GetClick, 3) == kStatusOk);
    CHECK(fixture.block[0] == 1);
    CHECK(fixture.block[1] == 2);
    CHECK(fixture.block[2] == krcm::display::kButtonLeft);

    // The line editor still completes the line.
    fixture.display.push_text("\n");
    fixture.block[0] = 0x300;
    fixture.block[1] = 16;
    CHECK(fixture.call(Command::ReadLine, 2) == 2);
    CHECK(fixture.memory.bytes[0x300] == 'a');
    CHECK(fixture.memory.bytes[0x301] == 'b');
}

TEST_CASE("PUT_CHAR writes a cell and rejects a code wider than 16 bits") {
    Fixture fixture;
    fixture.block[0] = 0x41;
    CHECK(fixture.call(Command::PutChar, 1) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).code == 0x41);
    CHECK(fixture.display.cursor_col() == 1);
    fixture.block[0] = 0x10041;
    CHECK(fixture.call(Command::PutChar, 1) == kStatusBadArgument);
}

TEST_CASE("PUT_STRING reads the guest buffer and clips the range") {
    Fixture fixture;
    fixture.memory.bytes[0x200] = 'h';
    fixture.memory.bytes[0x201] = 'i';
    fixture.block[0] = 0x200;
    fixture.block[1] = 2;
    CHECK(fixture.call(Command::PutString, 2) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).code == 'h');
    CHECK(fixture.display.cell(0, 1).code == 'i');

    fixture.block[0] = 0x1000;
    fixture.block[1] = 1;
    CHECK(fixture.call(Command::PutString, 2) == kStatusBadArgument);
    fixture.block[0] = 0x0FFE;
    fixture.block[1] = 4;
    CHECK(fixture.call(Command::PutString, 2) == kStatusBadArgument);
}

TEST_CASE("CURSOR validates its arguments") {
    Fixture fixture;
    fixture.block[0] = 5;
    fixture.block[1] = 7;
    fixture.block[2] = 1;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusOk);
    CHECK(fixture.display.cursor_row() == 5);
    CHECK(fixture.display.cursor_col() == 7);
    CHECK(fixture.display.cursor_visible());

    fixture.block[0] = 30;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusBadArgument);
    fixture.block[0] = 0;
    fixture.block[1] = 80;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusBadArgument);
    fixture.block[1] = 0;
    fixture.block[2] = 2;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusBadArgument);
}

TEST_CASE("SET_GRID resizes, preserves the lock state and rejects bad geometry") {
    Fixture fixture;
    fixture.block[0] = 10;
    fixture.block[1] = 20;
    fixture.block[2] = 1;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusOk);
    CHECK(fixture.display.rows() == 10);
    CHECK(fixture.display.cols() == 20);
    CHECK(fixture.display.grid_locked());

    fixture.display.put_string("keep");
    fixture.block[0] = 12;
    fixture.block[1] = 24;
    fixture.block[2] = 0;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusOk);
    CHECK(fixture.display.rows() == 12);
    CHECK(fixture.display.cols() == 24);
    CHECK_FALSE(fixture.display.grid_locked());
    CHECK(fixture.display.cell(0, 0).code == 'k');

    fixture.block[0] = 0;
    fixture.block[1] = 24;
    fixture.block[2] = 0;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusBadArgument);
    fixture.block[0] = 12;
    fixture.block[1] = 24;
    fixture.block[2] = 2;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusBadArgument);
}

TEST_CASE("SET_GRID answers GRID_FIXED only when a fixed policy refuses a geometry") {
    Fixture fixture;
    fixture.display.set_grid_fixed(true);
    CHECK(fixture.display.grid_fixed());

    // A different geometry is the policy refusal, with the display unchanged.
    fixture.block[0] = 10;
    fixture.block[1] = 20;
    fixture.block[2] = 0;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusGridFixed);
    CHECK(fixture.display.rows() == 30);
    CHECK(fixture.display.cols() == 80);

    // A request at the fixed geometry still applies, including the lock bit.
    fixture.block[0] = 30;
    fixture.block[1] = 80;
    fixture.block[2] = 1;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusOk);
    CHECK(fixture.display.grid_locked());
    fixture.block[2] = 0;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusOk);
    CHECK_FALSE(fixture.display.grid_locked());

    // A geometry the host could never satisfy is -1 whatever the policy.
    fixture.block[0] = 0;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusBadArgument);
    fixture.block[0] = 40000;
    fixture.block[1] = 80;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusBadArgument);

    // With the policy cleared, the same geometry request is applied.
    fixture.display.set_grid_fixed(false);
    fixture.block[0] = 10;
    fixture.block[1] = 20;
    CHECK(fixture.call(Command::SetGrid, 3) == kStatusOk);
    CHECK(fixture.display.rows() == 10);
    CHECK(fixture.display.cols() == 20);
}

TEST_CASE("CLEAR_CELLS and CLEAR_TO_EOL blank the span without moving the cursor") {
    Fixture fixture;
    fixture.display.set_color(0x00FFFFFFu, 0x000000FFu);
    fixture.display.put_string("abcdef");
    fixture.display.set_cursor(1, 2);
    fixture.block[0] = 3;
    CHECK(fixture.call(Command::ClearCells, 1) == kStatusOk);
    CHECK(fixture.display.cell(1, 2).code == 0);
    CHECK(fixture.display.cell(1, 4).code == 0);
    CHECK(fixture.display.cell(1, 2).background == 0x000000FFu);
    CHECK(fixture.display.cursor_row() == 1);
    CHECK(fixture.display.cursor_col() == 2);

    fixture.display.set_cursor(1, 75);
    CHECK(fixture.call(Command::ClearToEol, 0) == kStatusOk);
    for (std::uint16_t col = 75; col < 80; ++col) {
        CHECK(fixture.display.cell(1, col).code == 0);
    }
    CHECK(fixture.display.cursor_col() == 75);
}

TEST_CASE("CLEAR_CELLS has no upper count bound and clips at the row end") {
    Fixture fixture;
    fixture.display.set_cursor(1, 70);
    fixture.display.put(0x58);  // 'X' at (1, 70)
    fixture.display.set_cursor(1, 70);
    // The largest 32-bit count and a count just above 16 bits both erase to the row end and
    // succeed: the operation can never leave the cursor's row, so a large count is a clip.
    for (const std::uint32_t count : {std::uint32_t{0x10000u}, std::uint32_t{0xFFFFFFFFu}}) {
        fixture.display.set_cursor(1, 70);
        fixture.display.put(0x58);
        fixture.display.set_cursor(1, 70);
        fixture.block[0] = count;
        CHECK(fixture.call(Command::ClearCells, 1) == kStatusOk);
        CHECK(fixture.display.cell(1, 70).code == 0);
        CHECK(fixture.display.cell(1, 79).code == 0);
        CHECK(fixture.display.cursor_row() == 1);
        CHECK(fixture.display.cursor_col() == 70);
    }
}

TEST_CASE("READ_LINE bounds its capacity to the 16-bit block field") {
    TextDisplay display;
    FlatMemory memory(0x20000);
    std::uint32_t block[krcm::display::kCanonicalWords] = {};
    block[0] = 0x100;
    // A capacity above 0xFFFF is -1 and does not arm, even though the buffer range is valid.
    block[1] = 0x10000;
    CHECK(DisplayService::execute(display, memory, Command::ReadLine, block, 2) ==
          kStatusBadArgument);
    CHECK_FALSE(display.editor_active());
    // 0xFFFF is the largest representable capacity and is accepted: the poll arms.
    block[1] = 0xFFFF;
    CHECK(DisplayService::execute(display, memory, Command::ReadLine, block, 2) ==
          kStatusNotReady);
    CHECK(display.editor_active());
}

TEST_CASE("GET_CURSOR returns the row, column and visibility") {
    Fixture fixture;
    fixture.block[0] = 4;
    fixture.block[1] = 9;
    fixture.block[2] = 0;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusOk);
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 4);
    CHECK(fixture.block[1] == 9);
    CHECK(fixture.block[2] == 0);
}

TEST_CASE("READ_LINE_PREFILL seeds the editor and delivers the edited line") {
    Fixture fixture;
    const char prefill[] = "record";
    for (std::size_t index = 0; index < sizeof prefill; ++index) {
        fixture.memory.bytes[0x200 + index] = static_cast<std::uint8_t>(prefill[index]);
    }
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    fixture.block[2] = 0x200;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusNotReady);
    CHECK(fixture.display.editor_active());
    CHECK(fixture.display.cell(0, 0).code == 'r');
    CHECK(fixture.display.cell(0, 5).code == 'd');
    CHECK(fixture.display.cursor_col() == 6);

    fixture.display.push_text("x\n");
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == 7);
    CHECK(fixture.memory.bytes[0x300] == 'r');
    CHECK(fixture.memory.bytes[0x306] == 'x');
    CHECK(fixture.memory.bytes[0x307] == 0);
}

TEST_CASE("READ_LINE_PREFILL rejects a full buffer and malformed text") {
    Fixture fixture;
    for (int index = 0; index < 8; ++index) {
        fixture.memory.bytes[0x200 + static_cast<std::size_t>(index)] =
            static_cast<std::uint8_t>('0' + index);
    }
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    fixture.block[2] = 0x200;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusBadArgument);
    CHECK_FALSE(fixture.display.editor_active());

    fixture.memory.bytes[0x200] = static_cast<std::uint8_t>('\n');
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusBadArgument);
    CHECK_FALSE(fixture.display.editor_active());

    fixture.memory.bytes[0x200] = 0;
    fixture.block[2] = 0;
    fixture.block[1] = 0;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusBadArgument);
}

TEST_CASE("READ_LINE_PREFILL requires the prefill bytes inside guest memory") {
    Fixture fixture;
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    // One past the last valid byte is bad-argument and arms nothing. FlatMemory's
    // read() rejects it too; the SpyMemory case below proves the service guard
    // itself never lets the read through.
    fixture.block[2] = 0x1000;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusBadArgument);
    CHECK_FALSE(fixture.display.editor_active());

    // The last valid byte is inside memory; it is a NUL here, so the editor arms empty.
    fixture.block[2] = 0x0FFF;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusNotReady);
    CHECK(fixture.display.editor_active());
}

TEST_CASE("READ_LINE_PREFILL rejects a past-the-end address before calling read") {
    TextDisplay display;
    SpyMemory memory(0x1000);
    std::uint32_t block[krcm::display::kCanonicalWords] = {};
    block[0] = 0x300;  // valid output buffer inside guest memory
    block[1] = 8;
    block[2] = memory.size();  // one past the last valid byte
    CHECK(DisplayService::execute(display, memory, Command::ReadLinePrefill, block, 3) ==
          kStatusBadArgument);
    CHECK(memory.reads == 0);  // the guard fired before read() was reached
    CHECK_FALSE(memory.read_past_end);
    CHECK_FALSE(display.editor_active());

    // The last valid byte is still read: the guard is a boundary, not an over-reject.
    block[2] = memory.size() - 1;
    CHECK(DisplayService::execute(display, memory, Command::ReadLinePrefill, block, 3) ==
          kStatusNotReady);
    CHECK(memory.reads == 1);
    CHECK_FALSE(memory.read_past_end);
    CHECK(display.editor_active());
}

TEST_CASE("READ_LINE arms, polls and copies the completed line") {
    Fixture fixture;
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusNotReady);
    CHECK(fixture.display.editor_active());

    fixture.display.push_text("ok\n");
    CHECK(fixture.call(Command::ReadLine, 2) == 2);
    CHECK(fixture.memory.bytes[0x300] == 'o');
    CHECK(fixture.memory.bytes[0x301] == 'k');
    CHECK(fixture.memory.bytes[0x302] == 0);  // the service writes only the line bytes
    CHECK_FALSE(fixture.display.line_ready());

    fixture.block[1] = 0;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusBadArgument);
    fixture.block[0] = 0x1000;
    fixture.block[1] = 4;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusBadArgument);
}

TEST_CASE("READ_LINE rejects a buffer shorter than a completed line") {
    Fixture fixture;
    fixture.block[0] = 0x300;
    fixture.block[1] = 16;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusNotReady);
    fixture.display.push_text("hello\n");
    fixture.block[1] = 3;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusBadArgument);
    CHECK(fixture.display.line_ready());
    fixture.block[1] = 16;
    CHECK(fixture.call(Command::ReadLine, 2) == 5);
}

TEST_CASE("GET_KEY and GET_CLICK report an empty queue as not ready") {
    Fixture fixture;
    CHECK(fixture.call(Command::GetKey, 0) == kStatusNotReady);
    CHECK(fixture.call(Command::GetClick, 3) == kStatusNotReady);

    fixture.display.push_key(0x41);
    CHECK(fixture.call(Command::GetKey, 0) == 0x41);
    CHECK(fixture.call(Command::GetKey, 0) == kStatusNotReady);

    fixture.display.push_click(3, 4, kButtonLeft);
    CHECK(fixture.call(Command::GetClick, 3) == kStatusOk);
    CHECK(fixture.block[0] == 3);
    CHECK(fixture.block[1] == 4);
    CHECK(fixture.block[2] == kButtonLeft);
    CHECK(fixture.call(Command::GetClick, 3) == kStatusNotReady);
}

TEST_CASE("GET_KEY is not consumed by a code above the ABI key range") {
    Fixture fixture;
    // Out-of-range codes are refused at push time, so they cannot sit in the queue
    // and burn a poll by being popped and discarded here.
    fixture.display.push_key(static_cast<std::uint16_t>(krcm::display::kMaximumKeyCode + 1));
    fixture.display.push_key(0xFFFF);
    fixture.display.push_key('A');
    CHECK(fixture.call(Command::GetKey, 0) == 'A');
    CHECK(fixture.call(Command::GetKey, 0) == kStatusNotReady);

    fixture.display.push_key(krcm::display::kMaximumKeyCode);
    CHECK(fixture.call(Command::GetKey, 0) == krcm::display::kMaximumKeyCode);
    CHECK(fixture.call(Command::GetKey, 0) == kStatusNotReady);
}

TEST_CASE("CLEAR uses the current colours") {
    Fixture fixture;
    fixture.block[0] = 0x00FFFFFFu;
    fixture.block[1] = 0x000000FFu;
    CHECK(fixture.call(Command::SetColor, 2) == kStatusOk);
    CHECK(fixture.call(Command::Clear, 0) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).foreground == 0x00FFFFFFu);
    CHECK(fixture.display.cell(0, 0).background == 0x000000FFu);
}

TEST_CASE("READ_LINE and GET_KEY report end of input after a close") {
    Fixture fixture;
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusNotReady);
    fixture.display.push_text("ok\n");
    CHECK(fixture.call(Command::ReadLine, 2) == 2);
    fixture.display.close_input();
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusEndOfInput);
    CHECK(fixture.call(Command::GetKey, 0) == kStatusEndOfInput);

    // Argument validation is unchanged by the close: a bad buffer is still -1.
    fixture.block[1] = 0;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusBadArgument);
    fixture.block[1] = 8;
    fixture.block[0] = 0x1000;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusBadArgument);

    // Only input reports end of input; output still works.
    fixture.display.set_cursor(0, 0);
    fixture.block[0] = 0x41;
    CHECK(fixture.call(Command::PutChar, 1) == kStatusOk);
    CHECK(fixture.display.cell(0, 0).code == 0x41);
}

TEST_CASE("a line completed before a close is delivered before end of input") {
    Fixture fixture;
    fixture.block[0] = 0x300;
    fixture.block[1] = 8;
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusNotReady);
    fixture.display.push_text("hi\n");
    fixture.display.close_input();
    CHECK(fixture.call(Command::ReadLine, 2) == 2);
    CHECK(fixture.memory.bytes[0x300] == 'h');
    CHECK(fixture.memory.bytes[0x301] == 'i');
    CHECK(fixture.call(Command::ReadLine, 2) == kStatusEndOfInput);
}

TEST_CASE("queued keys drain before GET_KEY reports end of input") {
    Fixture fixture;
    fixture.display.push_key(0x41);
    fixture.display.push_key(0x42);
    fixture.display.close_input();
    CHECK(fixture.call(Command::GetKey, 0) == 0x41);
    CHECK(fixture.call(Command::GetKey, 0) == 0x42);
    CHECK(fixture.call(Command::GetKey, 0) == kStatusEndOfInput);
    // Clicks are a separate device and never report end of input.
    CHECK(fixture.call(Command::GetClick, 3) == kStatusNotReady);
}

TEST_CASE("SET_VIEWPORT, GET_VIEWPORT and RESET_VIEWPORT round-trip") {
    Fixture fixture;
    fixture.block[0] = 2;
    fixture.block[1] = 3;
    fixture.block[2] = 4;
    fixture.block[3] = 5;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);
    const krcm::display::Viewport viewport = fixture.display.viewport();
    CHECK(viewport.row == 2);
    CHECK(viewport.col == 3);
    CHECK(viewport.rows == 4);
    CHECK(viewport.cols == 5);

    fixture.block[0] = fixture.block[1] = fixture.block[2] = fixture.block[3] = 0;
    CHECK(fixture.call(Command::GetViewport, 4) == kStatusOk);
    CHECK(fixture.block[0] == 2);
    CHECK(fixture.block[1] == 3);
    CHECK(fixture.block[2] == 4);
    CHECK(fixture.block[3] == 5);

    CHECK(fixture.call(Command::ResetViewport, 0) == kStatusOk);
    CHECK(fixture.display.viewport_full());
    CHECK(fixture.call(Command::GetViewport, 4) == kStatusOk);
    CHECK(fixture.block[0] == 0);
    CHECK(fixture.block[1] == 0);
    CHECK(fixture.block[2] == fixture.display.rows());
    CHECK(fixture.block[3] == fixture.display.cols());
}

TEST_CASE("invalid SET_VIEWPORT leaves the rectangle unchanged") {
    Fixture fixture;
    fixture.block[0] = 2;
    fixture.block[1] = 3;
    fixture.block[2] = 4;
    fixture.block[3] = 5;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);
    const krcm::display::Viewport before = fixture.display.viewport();

    const std::uint32_t invalid[][4] = {
        {0, 0, 0, 1}, {0, 0, 1, 0}, {30, 0, 1, 1}, {0, 80, 1, 1},
        {28, 0, 3, 1}, {0, 78, 1, 3}, {0x10000u, 0, 1, 1}, {0, 0, 0x10000u, 1},
    };
    for (const auto& fields : invalid) {
        for (std::size_t index = 0; index < 4; ++index) {
            fixture.block[index] = fields[index];
        }
        CHECK(fixture.call(Command::SetViewport, 4) == kStatusBadArgument);
        const krcm::display::Viewport after = fixture.display.viewport();
        CHECK(after.row == before.row);
        CHECK(after.col == before.col);
        CHECK(after.rows == before.rows);
        CHECK(after.cols == before.cols);
    }
}

TEST_CASE("viewport bounds CURSOR, CLEAR, erase and line editing") {
    Fixture fixture;
    // Outside markers are written before the viewport is narrowed.
    fixture.display.set_cursor(2, 2);
    fixture.display.put('O');
    fixture.display.set_cursor(2, 7);
    fixture.display.put('R');
    fixture.display.set_cursor(4, 0);
    fixture.display.put('X');
    fixture.block[0] = 2;
    fixture.block[1] = 3;
    fixture.block[2] = 2;
    fixture.block[3] = 4;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);

    // CURSOR is relative to the active rectangle's top-left.
    fixture.block[0] = 2;
    fixture.block[1] = 2;
    fixture.block[2] = 1;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusBadArgument);
    fixture.block[0] = 0;
    fixture.block[1] = 1;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusOk);
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 0);
    CHECK(fixture.block[1] == 1);

    // CLEAR only blanks the rectangle.
    CHECK(fixture.call(Command::Clear, 0) == kStatusOk);
    CHECK(fixture.display.cell(2, 2).code == 'O');
    CHECK(fixture.display.cell(2, 3).code == 0);
    CHECK(fixture.display.cell(2, 7).code == 'R');
    CHECK(fixture.display.cell(4, 0).code == 'X');
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 0);
    CHECK(fixture.block[1] == 0);
    CHECK(fixture.display.cursor_row() == 2);
    CHECK(fixture.display.cursor_col() == 3);

    // CLEAR_TO_EOL clips at the viewport's right edge (column 6).
    fixture.display.set_cursor(2, 3);
    fixture.display.put('a');
    fixture.display.set_cursor(2, 4);
    fixture.display.put('b');
    fixture.display.set_cursor(2, 3);
    CHECK(fixture.call(Command::ClearToEol, 0) == kStatusOk);
    CHECK(fixture.display.cell(2, 3).code == 0);
    CHECK(fixture.display.cell(2, 4).code == 0);
    fixture.display.set_cursor(2, 6);
    fixture.display.put('Q');
    fixture.display.set_cursor(2, 5);
    fixture.block[0] = 1;
    CHECK(fixture.call(Command::ClearCells, 1) == kStatusOk);
    CHECK(fixture.display.cell(2, 6).code == 'Q');

    // PREFILL may not be wider than the columns left in the viewport row.
    const char prefill[] = "abcd";
    for (std::size_t index = 0; index < sizeof prefill; ++index) {
        fixture.memory.bytes[0x200 + index] = static_cast<std::uint8_t>(prefill[index]);
    }
    fixture.display.set_cursor(2, 4);
    fixture.block[0] = 0x300;
    fixture.block[1] = 16;
    fixture.block[2] = 0x200;
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusBadArgument);
    CHECK_FALSE(fixture.display.editor_active());
    fixture.display.set_cursor(2, 3);
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == kStatusNotReady);
    CHECK(fixture.display.editor_active());
    CHECK(fixture.display.cell(2, 3).code == 'a');
    CHECK(fixture.display.cell(2, 6).code == 'd');
    fixture.display.push_text("\n");
    CHECK(fixture.call(Command::ReadLinePrefill, 3) == 4);
}

TEST_CASE("CURSOR and GET_CURSOR use viewport-relative coordinates") {
    Fixture fixture;
    fixture.block[0] = 5;
    fixture.block[1] = 7;
    fixture.block[2] = 10;
    fixture.block[3] = 20;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);

    fixture.block[0] = 0;
    fixture.block[1] = 0;
    fixture.block[2] = 1;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusOk);
    CHECK(fixture.display.cursor_row() == 5);
    CHECK(fixture.display.cursor_col() == 7);
    fixture.block[0] = 'x';
    CHECK(fixture.call(Command::PutChar, 1) == kStatusOk);
    CHECK(fixture.display.cell(5, 7).code == 'x');
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 0);
    CHECK(fixture.block[1] == 1);

    fixture.block[0] = 9;
    fixture.block[1] = 19;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusOk);
    CHECK(fixture.display.cursor_row() == 14);
    CHECK(fixture.display.cursor_col() == 26);

    fixture.block[0] = 10;
    fixture.block[1] = 0;
    CHECK(fixture.call(Command::Cursor, 3) == kStatusBadArgument);
    CHECK(fixture.display.cursor_row() == 14);
    CHECK(fixture.display.cursor_col() == 26);

    // Moving the viewport carries the relative cursor cell with it.
    fixture.block[0] = 2;
    fixture.block[1] = 3;
    fixture.block[2] = 10;
    fixture.block[3] = 20;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);
    CHECK(fixture.display.cursor_row() == 11);
    CHECK(fixture.display.cursor_col() == 22);
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 9);
    CHECK(fixture.block[1] == 19);

    // A smaller viewport clamps the relative row and column.
    fixture.block[0] = 0;
    fixture.block[1] = 0;
    fixture.block[2] = 4;
    fixture.block[3] = 5;
    CHECK(fixture.call(Command::SetViewport, 4) == kStatusOk);
    CHECK(fixture.call(Command::GetCursor, 3) == kStatusOk);
    CHECK(fixture.block[0] == 3);
    CHECK(fixture.block[1] == 4);
}
