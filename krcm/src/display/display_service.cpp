#include "krcm/display/display_service.h"

#include <algorithm>
#include <array>

namespace krcm::display {
namespace {

// The largest line, guest string and marshalled field a front end can ask for through the
// canonical block (docs/display-abi.md §5.2). A 16-bit VM cannot exceed this, and the service
// keeps the limit explicit so a 32-bit guest cannot make a host read an unbounded buffer.
constexpr std::uint32_t kMaximumTransfer = kMaximumFieldValue;

// Whether `command` is one of the ABI's commands. `required_words` returns 0 for an
// unknown number too, so the dispatcher cannot tell the two apart through that table.
[[nodiscard]] bool known_command(Command command) noexcept {
    switch (command) {
    case Command::Info:
    case Command::Clear:
    case Command::SetColor:
    case Command::GetColor:
    case Command::PutChar:
    case Command::PutString:
    case Command::Cursor:
    case Command::ReadLine:
    case Command::GetKey:
    case Command::GetClick:
    case Command::SetGrid:
    case Command::ClearCells:
    case Command::ClearToEol:
    case Command::GetCursor:
    case Command::ReadLinePrefill:
    case Command::SetViewport:
    case Command::GetViewport:
    case Command::ResetViewport:
    case Command::ChangeColorBg:
    case Command::ChangeColorFg:
        return true;
    }
    return false;
}

}  // namespace

std::uint32_t DisplayService::required_words(Command command) noexcept {
    switch (command) {
    case Command::Info:
        return 4;
    case Command::Clear:
        return 0;
    case Command::SetColor:
        return 2;
    case Command::GetColor:
        return 2;
    case Command::PutChar:
        return 1;
    case Command::PutString:
        return 2;
    case Command::Cursor:
        return 3;
    case Command::ReadLine:
        return 2;
    case Command::GetKey:
        return 0;
    case Command::GetClick:
        return 3;
    case Command::SetGrid:
        return 3;
    case Command::ClearCells:
        return 1;
    case Command::ClearToEol:
        return 0;
    case Command::GetCursor:
        return 3;
    case Command::ReadLinePrefill:
        return 3;
    case Command::SetViewport:
        return 4;
    case Command::GetViewport:
        return 4;
    case Command::ResetViewport:
        return 0;
    case Command::ChangeColorBg:
    case Command::ChangeColorFg:
        return 5;
    }
    return 0;
}

std::int32_t DisplayService::execute(TextDisplay& display, DisplayMemory& memory,
                                     Command command, std::uint32_t* block,
                                     std::uint32_t words) {
    // An unknown command is -3 whatever words the caller supplies (docs/display-abi.md
    // section 4); the exact-word-count rule applies only to a known command.
    if (!known_command(command)) {
        return kStatusUnknownCommand;
    }
    if (words != required_words(command)) {
        return kStatusBadArgument;
    }

    switch (command) {
    case Command::Info: {
        const Info info = display.info();
        block[0] = info.abi_version;
        block[1] = info.rows;
        block[2] = info.cols;
        block[3] = 0;
        return kStatusOk;
    }
    case Command::Clear:
        display.clear_viewport();
        return kStatusOk;
    case Command::SetColor:
        display.set_color(block[0], block[1]);
        return kStatusOk;
    case Command::GetColor:
        block[0] = display.foreground();
        block[1] = display.background();
        return kStatusOk;
    case Command::PutChar:
        // A cell code is a 16-bit quantity in every binding. A 16-bit VM's wrapper rejects an
        // out-of-range code before marshalling, so no VM truncates it.
        if (block[0] > kMaximumCellCode) return kStatusBadArgument;
        display.put(static_cast<std::uint16_t>(block[0]));
        return kStatusOk;
    case Command::PutString: {
        const std::uint32_t address = block[0];
        const std::uint32_t count = block[1];
        if (count > kMaximumTransfer) return kStatusBadArgument;
        if (address > memory.size() || count > memory.size() - address) {
            return kStatusBadArgument;
        }
        std::array<std::uint8_t, 256> bytes{};
        for (std::uint32_t offset = 0; offset < count;) {
            const std::uint32_t chunk = std::min<std::uint32_t>(
                static_cast<std::uint32_t>(bytes.size()), count - offset);

            if (!memory.read(address + offset, bytes.data(), chunk)) {
                return kStatusBadArgument;
            }
            for (std::uint32_t index = 0; index < chunk; ++index) {
                display.put(static_cast<std::uint16_t>(bytes[index]));
            }
            offset += chunk;
        }
        return kStatusOk;
    }
    case Command::Cursor: {
        const std::uint32_t row = block[0];
        const std::uint32_t col = block[1];
        const std::uint32_t visible = block[2];
        const Viewport viewport = display.viewport();
        if (row > 0xFFFFu || col > 0xFFFFu || visible > 1 ||
            row < viewport.row || col < viewport.col ||
            row >= static_cast<std::uint32_t>(viewport.row) + viewport.rows ||
            col >= static_cast<std::uint32_t>(viewport.col) + viewport.cols) {
            return kStatusBadArgument;
        }
        display.set_cursor(static_cast<std::uint16_t>(row), static_cast<std::uint16_t>(col));
        display.set_cursor_visible(visible != 0);
        return kStatusOk;
    }
    case Command::ReadLine: {
        const std::uint32_t buffer = block[0];
        const std::uint32_t capacity = block[1];
        // A capacity is a 16-bit field (§5.2): above 0xFFFF is -1 before arming or consuming.
        if (capacity == 0 || capacity > kMaximumTransfer) return kStatusBadArgument;
        if (!memory.valid_range(buffer, capacity)) return kStatusBadArgument;
        if (!display.line_ready()) {
            if (display.input_closed()) return kStatusEndOfInput;
            display.arm_line_editor(static_cast<std::uint16_t>(capacity));
            return kStatusNotReady;
        }
        if (display.pending_line_length() > capacity) return kStatusBadArgument;
        const std::optional<std::string> line = display.take_line();
        if (!memory.write(buffer, reinterpret_cast<const std::uint8_t*>(line->data()),
                          static_cast<std::uint32_t>(line->size()))) {
            return kStatusBadArgument;
        }
        return static_cast<std::int32_t>(line->size());
    }
    case Command::ReadLinePrefill: {
        const std::uint32_t buffer = block[0];
        const std::uint32_t capacity = block[1];
        const std::uint32_t prefill_address = block[2];
        // A capacity is a 16-bit field (§5.2): above 0xFFFF is -1 before arming or consuming.
        if (capacity == 0 || capacity > kMaximumTransfer) return kStatusBadArgument;
        if (!memory.valid_range(buffer, capacity)) return kStatusBadArgument;
        if (!display.line_ready()) {
            if (display.input_closed()) return kStatusEndOfInput;
            std::string prefill;
            if (prefill_address != 0 && !display.editor_active()) {
                // The prefill must be a NUL-terminated printable-ASCII line that leaves room
                // for the output terminator and fits the remaining columns.
                for (std::uint32_t offset = 0; offset < capacity; ++offset) {
                    // The byte at prefill_address + offset must be inside guest memory.
                    // This strict form rejects the one-past-end address before read();
                    // the DisplayMemory contract is a backstop, not the only check.
                    if (prefill_address >= memory.size() ||
                        offset >= memory.size() - prefill_address) {
                        return kStatusBadArgument;
                    }
                    std::uint8_t byte = 0;
                    if (!memory.read(prefill_address + offset, &byte, 1)) {
                        return kStatusBadArgument;
                    }
                    if (byte == 0) break;
                    if (byte < 0x20u || byte > 0x7Eu) return kStatusBadArgument;
                    prefill.push_back(static_cast<char>(byte));
                }
                if (prefill.size() >= capacity) return kStatusBadArgument;
                const Viewport viewport = display.viewport();
                if (prefill.size() >
                    static_cast<std::size_t>(viewport.col) + viewport.cols -
                        display.cursor_col()) {
                    return kStatusBadArgument;
                }
            }
            display.arm_line_editor(static_cast<std::uint16_t>(capacity), prefill);
            return kStatusNotReady;
        }
        if (display.pending_line_length() > capacity) return kStatusBadArgument;
        const std::optional<std::string> line = display.take_line();
        if (!memory.write(buffer, reinterpret_cast<const std::uint8_t*>(line->data()),
                          static_cast<std::uint32_t>(line->size()))) {
            return kStatusBadArgument;
        }
        return static_cast<std::int32_t>(line->size());
    }
    case Command::GetKey: {
        const int key = display.get_key();
        if (key == kStatusNotReady && display.input_closed()) return kStatusEndOfInput;
        if (key < 0 || key > kMaximumKeyCode) return kStatusNotReady;
        return key;
    }
    case Command::GetClick: {
        Click click;
        if (!display.take_click(click)) return kStatusNotReady;
        block[0] = click.row;
        block[1] = click.col;
        block[2] = click.buttons;
        return kStatusOk;
    }
    case Command::SetGrid: {
        const std::uint32_t rows = block[0];
        const std::uint32_t cols = block[1];
        const std::uint32_t locked = block[2];
        if (rows > 0xFFFFu || cols > 0xFFFFu || rows == 0 || cols == 0 ||
            locked > 1) {
            return kStatusBadArgument;
        }
        const auto requested_rows = static_cast<std::uint16_t>(rows);
        const auto requested_cols = static_cast<std::uint16_t>(cols);
        // A bad geometry is -1 whatever the policy: a request the host could never satisfy is
        // not a policy refusal.
        if (!TextDisplay::valid_geometry(requested_rows, requested_cols)) {
            return kStatusBadArgument;
        }
        // A fixed host grid applies lock changes but refuses a different geometry with -5.
        if (display.grid_fixed() &&
            (requested_rows != display.rows() || requested_cols != display.cols())) {
            return kStatusGridFixed;
        }
        if (!display.set_grid(requested_rows, requested_cols, locked != 0)) {
            return kStatusBadArgument;
        }
        return kStatusOk;
    }
    case Command::ClearCells:
        // The count has no upper bound: the display erases at most the cells left in the
        // cursor's row, so any value at or above the row end clips (§6.13).
        display.clear_cells(block[0]);
        return kStatusOk;
    case Command::ClearToEol:
        display.clear_to_eol();
        return kStatusOk;
    case Command::GetCursor:
        block[0] = display.cursor_row();
        block[1] = display.cursor_col();
        block[2] = display.cursor_visible() ? 1u : 0u;
        return kStatusOk;
    case Command::SetViewport: {
        if (block[0] > kMaximumFieldValue || block[1] > kMaximumFieldValue ||
            block[2] > kMaximumFieldValue || block[3] > kMaximumFieldValue) {
            return kStatusBadArgument;
        }
        const Viewport viewport{
            static_cast<std::uint16_t>(block[0]), static_cast<std::uint16_t>(block[1]),
            static_cast<std::uint16_t>(block[2]), static_cast<std::uint16_t>(block[3])};
        if (!display.set_viewport(viewport)) {
            return kStatusBadArgument;
        }
        return kStatusOk;
    }
    case Command::GetViewport: {
        const Viewport viewport = display.viewport();
        block[0] = viewport.row;
        block[1] = viewport.col;
        block[2] = viewport.rows;
        block[3] = viewport.cols;
        return kStatusOk;
    }
    case Command::ResetViewport:
        display.reset_viewport();
        return kStatusOk;
    case Command::ChangeColorBg:
    case Command::ChangeColorFg: {
        // row, col, width and height are 16-bit quantities in every binding. The colour
        // is a full 32-bit XRGB8888 word stored verbatim.
        if (block[0] > kMaximumFieldValue || block[1] > kMaximumFieldValue ||
            block[2] > kMaximumFieldValue || block[3] > kMaximumFieldValue) {
            return kStatusBadArgument;
        }
        if (block[2] == 0 || block[3] == 0) return kStatusOk;
        const Viewport viewport = display.viewport();
        // The rectangle is relative to the active viewport's top-left and clipped to it;
        // parts outside the viewport are ignored and the command still succeeds.
        const std::uint32_t left = static_cast<std::uint32_t>(viewport.col) + block[1];
        const std::uint32_t top = static_cast<std::uint32_t>(viewport.row) + block[0];
        const std::uint32_t right = std::min<std::uint32_t>(
            static_cast<std::uint32_t>(viewport.col) + viewport.cols, left + block[2]);
        const std::uint32_t bottom = std::min<std::uint32_t>(
            static_cast<std::uint32_t>(viewport.row) + viewport.rows, top + block[3]);
        if (left >= right || top >= bottom) return kStatusOk;
        const auto width = static_cast<std::uint16_t>(right - left);
        const auto height = static_cast<std::uint16_t>(bottom - top);
        if (command == Command::ChangeColorBg) {
            display.change_color_bg(static_cast<std::uint16_t>(top),
                                    static_cast<std::uint16_t>(left), width, height,
                                    block[4]);
        } else {
            display.change_color_fg(static_cast<std::uint16_t>(top),
                                    static_cast<std::uint16_t>(left), width, height,
                                    block[4]);
        }
        return kStatusOk;
    }
    }
    return kStatusUnknownCommand;
}

}  // namespace krcm::display
