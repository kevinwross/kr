#pragma once

// The cross-VM display-parity matrix.
//
// One behavioural table for the display family's guest binding (docs/display-abi.md):
// line editor, end of input, keys, clicks and the grid. A VM's suite supplies a Binding
// over its own hypercall front end (the guest block marshalling and the guest memory
// map) plus the shared TextDisplay it drives; the matrix then asserts the documented
// family behaviour through that binding. The same case list therefore runs on kr32, kr216,
// kr232 and on the reference service binding in krcm's own suite, so a binding that drifts
// fails at the case that names the rule, and nothing is asserted twice with two meanings.
//
// The matrix is framework-neutral: it records failures in an Outcome and the hosting suite
// converts them to its own CHECK. It is header-only so every suite includes the one table;
// there is no second copy to drift.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "krcm/display/display_abi.h"
#include "krcm/display/display_service.h"
#include "krcm/display/text_display.h"

namespace display_parity {

using krcm::display::Command;
using krcm::display::TextDisplay;

// One VM's display binding under test.
//
// `execute` runs one command the way the guest would, with the canonical block fields
// given in canonical order; the binding marshals them into its own guest block, runs its
// own hypercall front end, and reports the status/result plus (for commands that carry an
// output block) the canonical out fields. Values above 0xFFFF only occur for the 32-bit
// bindings; a 16-bit binding never has to carry them (wide_block() is false and the
// matrix skips the rules that need such a value).
//
// `execute_raw` runs a command with a caller-chosen block address and byte length so the
// matrix can probe a malformed block, and `write_guest`/`read_guest` are the guest byte
// buffers a READ_LINE/PUT_STRING carries. `display()` is the shared host device, which is
// how the matrix observes host state the guest cannot see (echo, cursor, queues, editor).
class Binding {
public:
    virtual ~Binding() = default;

    // Returns the binding, its guest and its device to the power-on default state.
    virtual void reset() = 0;

    // The shared host text display the binding drives.
    [[nodiscard]] virtual TextDisplay& display() = 0;

    // Writes/reads `size` bytes at a guest address in the binding's own address space.
    virtual bool write_guest(std::uint32_t address, const void* data, std::size_t size) = 0;
    virtual bool read_guest(std::uint32_t address, void* data, std::size_t size) = 0;

    // Runs `command` with `fields` (canonical order). When `out` is non-null it is resized
    // to the command's canonical out-word count and filled from the guest block.
    virtual std::int32_t execute(Command command,
                                 const std::vector<std::uint32_t>& fields,
                                 std::vector<std::uint32_t>* out) = 0;

    // Runs a raw command with the given guest block address and byte length.
    virtual std::int32_t execute_raw(Command command, std::uint32_t block_address,
                                     std::uint32_t block_length) = 0;

    // Guest scratch ranges the matrix may use.
    [[nodiscard]] virtual std::uint32_t block_address() const = 0;
    [[nodiscard]] virtual std::uint32_t buffer_address() const = 0;
    [[nodiscard]] virtual std::uint32_t string_address() const = 0;

    // The exact guest block byte length the binding expects for `command` (its own
    // marshalling of the canonical block; a 16-bit colour splits into two words).
    [[nodiscard]] virtual std::uint32_t block_bytes(Command command) const = 0;

    // False for a 16-bit guest block: a field above 0xFFFF is not expressible there.
    [[nodiscard]] virtual bool wide_block() const = 0;
};

// The failures one case produced, with the expectation text of each failed check.
struct Outcome {
    int checks = 0;
    std::vector<std::string> messages;

    [[nodiscard]] int failures() const noexcept {
        return static_cast<int>(messages.size());
    }
    [[nodiscard]] bool ok() const noexcept { return messages.empty(); }
};

// The helpers a case uses; one Runner is bound to one Binding and one Outcome.
class Runner {
public:
    Runner(Binding& binding, Outcome& outcome) noexcept : binding_(binding), outcome_(outcome) {}

    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    [[nodiscard]] Binding& binding() noexcept { return binding_; }
    [[nodiscard]] TextDisplay& display() noexcept { return binding_.display(); }

    // Runs one command; `out` keeps any output block fields.
    std::int32_t call(Command command, std::vector<std::uint32_t> fields = {}) {
        return binding_.execute(command, fields, nullptr);
    }
    std::int32_t call_out(Command command, std::vector<std::uint32_t> fields,
                          std::vector<std::uint32_t>& out) {
        return binding_.execute(command, fields, &out);
    }
    std::int32_t raw(Command command, std::uint32_t block_address, std::uint32_t block_length) {
        return binding_.execute_raw(command, block_address, block_length);
    }

    bool write_guest(std::uint32_t address, std::string_view bytes) {
        return binding_.write_guest(address, bytes.data(), bytes.size());
    }
    [[nodiscard]] std::string read_guest(std::uint32_t address, std::size_t count) {
        std::string bytes(count, '\0');
        if (!binding_.read_guest(address, bytes.data(), count)) {
            return {};
        }
        return bytes;
    }

    // Records a failure only; `what` names the rule that failed.
    void check(bool ok, std::string what) {
        ++outcome_.checks;
        if (!ok) {
            outcome_.messages.push_back(std::move(what));
        }
    }
    void check_equal(std::int64_t actual, std::int64_t expected, std::string what) {
        check(actual == expected, std::move(what) + " (got " + std::to_string(actual) +
                                       ", expected " + std::to_string(expected) + ")");
    }
    void check_equal_u(std::uint64_t actual, std::uint64_t expected, std::string what) {
        check(actual == expected, std::move(what) + " (got " + std::to_string(actual) +
                                       ", expected " + std::to_string(expected) + ")");
    }
    void check_text(const std::string& actual, std::string_view expected, std::string what) {
        check(actual == expected, std::move(what) + " (got \"" + actual + "\", expected \"" +
                                       std::string(expected) + "\")");
    }

    // Arms the line editor through READ_LINE at the guest buffer and reports the status.
    std::int32_t arm_line(std::uint32_t capacity) {
        return call(Command::ReadLine,
                    {binding_.buffer_address(), capacity});
    }

private:
    Binding& binding_;
    Outcome& outcome_;
};

using CaseFunction = void (*)(Runner&);

struct Case {
    const char* name;
    CaseFunction run;
};

// ---- line editor ----------------------------------------------------------------

namespace cases {

inline void line_editor_arms_on_the_first_poll(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady,
                  "the first READ_LINE poll answers not-ready");
    r.check(r.display().editor_active(), "the first READ_LINE poll arms the editor");
    r.check_equal(r.display().cursor_row(), 0, "the editor arms at the cursor row");
    r.check_equal(r.display().cursor_col(), 0, "the editor arms at the cursor column");
    // A poll while the line is being edited answers not-ready and leaves the editor alone.
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady,
                  "a later poll while editing answers not-ready");
    r.check(r.display().editor_active(), "a later poll leaves the editor armed");
}

inline void line_editor_echoes_typing_and_completes(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("hi");
    r.check_equal_u(r.display().cell(0, 0).code, 'h', "the editor echoes the first byte");
    r.check_equal_u(r.display().cell(0, 1).code, 'i', "the editor echoes the second byte");
    r.check_equal(r.display().cursor_col(), 2, "the echo advances the cursor");
    r.display().push_text("\n");
    r.check(r.display().line_ready(), "Enter completes the line");
    r.check(!r.display().editor_active(), "Enter ends the edit");
    r.check_equal_u(r.display().pending_line_length(), 2, "the completed line is two bytes");
    r.check_equal(r.display().cursor_row(), 1, "Enter moves the cursor to the next row");
    r.check_equal(r.display().cursor_col(), 0, "Enter moves the cursor to column 0");
    r.check_equal_u(r.display().cell(0, 0).code, 'h', "the echo stays visible after Enter");

    r.check_equal(r.call(Command::ReadLine,
                         {r.binding().buffer_address(), 16}),
                  2, "the next poll returns the line length");
    r.check_text(r.read_guest(r.binding().buffer_address(), 2), "hi",
                 "the delivered buffer holds the line");
    r.check_equal(r.call(Command::ReadLine,
                         {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusNotReady, "the poll after delivery arms a new editor");
}

inline void line_editor_backspace_and_arrows_edit(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_key('a');
    r.display().push_key('b');
    r.display().push_key(krcm::display::kKeyBackspace);
    r.display().push_key('c');
    r.display().push_key(krcm::display::kKeyLeft);
    r.display().push_key('X');
    r.check_equal_u(r.display().cell(0, 0).code, 'a', "the draft echo starts with 'a'");
    r.check_equal_u(r.display().cell(0, 1).code, 'X', "Left then X inserts before the caret");
    r.check_equal_u(r.display().cell(0, 2).code, 'c', "the edited draft keeps its last byte");
    r.display().push_key(krcm::display::kKeyEnter);
    const std::int32_t length = r.call(Command::ReadLine,
                                       {r.binding().buffer_address(), 16});
    r.check_equal(length, 3, "the edited draft is three bytes");
    r.check_text(r.read_guest(r.binding().buffer_address(), 3), "aXc",
                 "Backspace, Left and insertion edit the delivered line");
}

inline void line_editor_ignores_keys_it_does_not_handle(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    // Tab is not an editor key and is not printable: the editor consumes it silently.
    r.display().push_key(krcm::display::kKeyTab);
    // 0x7F is not printable ASCII, so it is consumed without being stored.
    r.display().push_key(0x7F);
    r.display().push_text("q\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 1,
                  "the printable key is delivered");
    r.check_text(r.read_guest(r.binding().buffer_address(), 1), "q",
                 "only the printable key reached the line");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "a key the editor ignored is not queued for GET_KEY");
}

inline void line_editor_enter_moves_the_cursor_on(Runner& r) {
    r.check_equal(r.call(Command::Cursor, {2, 5, 1}), krcm::display::kStatusOk,
                  "CURSOR moves the guest cursor");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms at the cursor");
    r.display().push_text("ab\n");
    r.check_equal_u(r.display().cell(2, 5).code, 'a', "the echo draws at the arming row");
    r.check_equal_u(r.display().cell(2, 6).code, 'b', "the echo draws at the arming column");
    r.check_equal(r.display().cursor_row(), 3, "Enter advances from the arming row");
    r.check_equal(r.display().cursor_col(), 0, "Enter zeroes the cursor column");
}

inline void line_editor_escape_cancels(Runner& r) {
    r.check_equal(r.call(Command::Cursor, {1, 3, 1}), krcm::display::kStatusOk,
                  "CURSOR moves the guest cursor");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("abc");
    r.display().push_key(krcm::display::kKeyEscape);
    r.check(!r.display().editor_active(), "Escape ends the edit");
    r.check(!r.display().line_ready(), "Escape delivers no line");
    r.check_equal_u(r.display().cell(1, 3).code, 0, "Escape erases the echo");
    r.check_equal_u(r.display().cell(1, 5).code, 0, "Escape erases the whole echo");
    r.check_equal(r.display().cursor_row(), 1, "Escape restores the arming row");
    r.check_equal(r.display().cursor_col(), 3, "Escape restores the arming column");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady,
                  "the poll after Escape arms a fresh editor");
}

inline void line_editor_caps_the_line_at_capacity(Runner& r) {
    r.check_equal(r.arm_line(4), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("abcdef\n");
    r.check_equal_u(r.display().pending_line_length(), 3,
                    "the editor caps the line at capacity - 1 bytes");
    const std::int32_t length = r.call(Command::ReadLine,
                                       {r.binding().buffer_address(), 4});
    r.check_equal(length, 3, "the capped line is delivered");
    r.check_text(r.read_guest(r.binding().buffer_address(), 3), "abc",
                 "the delivered line holds the capped prefix");
}

inline void line_editor_delivers_only_when_the_buffer_fits(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("hello\n");
    r.check(r.display().line_ready(), "the line completes");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 3}),
                  krcm::display::kStatusBadArgument,
                  "a poll whose capacity cannot hold the line answers bad-argument");
    r.check(r.display().line_ready(), "a bad poll leaves the completed line pending");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 5,
                  "a poll with room delivers the line");
    r.check_text(r.read_guest(r.binding().buffer_address(), 5), "hello",
                 "the line is copied once the buffer fits");
}

inline void line_editor_prefill_seeds_the_draft(Runner& r) {
    r.check(r.write_guest(r.binding().string_address(), "record"),
            "the prefill string is writable guest memory");
    r.check_equal(r.call(Command::ReadLinePrefill,
                         {r.binding().buffer_address(), 16,
                          r.binding().string_address()}),
                  krcm::display::kStatusNotReady, "READ_LINE_PREFILL arms");
    r.check(r.display().editor_active(), "the prefill arms the editor");
    r.check_equal_u(r.display().cell(0, 0).code, 'r', "the prefill is echoed");
    r.check_equal_u(r.display().cell(0, 5).code, 'd', "the whole prefill is echoed");
    r.check_equal(r.display().cursor_col(), 6, "the caret starts after the prefill");
    r.display().push_text("x\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 7,
                  "the edited prefill is delivered");
    r.check_text(r.read_guest(r.binding().buffer_address(), 7), "recordx",
                 "the delivered line is the prefill plus the edit");
}

inline void line_editor_rejects_a_bad_prefill(Runner& r) {
    // No terminator inside the capacity: four printable bytes for a capacity of four.
    r.check(r.write_guest(r.binding().string_address(), "abcd"),
            "the prefill string is writable guest memory");
    r.check_equal(r.call(Command::ReadLinePrefill,
                         {r.binding().buffer_address(), 4,
                          r.binding().string_address()}),
                  krcm::display::kStatusBadArgument,
                  "a prefill with no room for the terminator is bad-argument");
    r.check(!r.display().editor_active(), "a rejected prefill does not arm the editor");

    // A non-printable byte before the terminator is not a valid prefill.
    const char bad[] = {'a', 'b', static_cast<char>(0x01), '\0'};
    r.check(r.binding().write_guest(r.binding().string_address(), bad, sizeof bad),
            "the bad prefill is writable guest memory");
    r.check_equal(r.call(Command::ReadLinePrefill,
                         {r.binding().buffer_address(), 16,
                          r.binding().string_address()}),
                  krcm::display::kStatusBadArgument,
                  "a non-printable prefill byte is bad-argument");
    r.check(!r.display().editor_active(), "a non-printable prefill does not arm the editor");
}

inline void guest_strings_are_byte_oriented(Runner& r) {
    // Guest strings are 8-bit ASCII today: each byte is one 16-bit cell code, so a high
    // byte is stored as its own code rather than being treated as UTF-8.
    const char bytes[] = {'A', static_cast<char>(0x80), static_cast<char>(0xFF)};
    r.check(r.binding().write_guest(r.binding().string_address(), bytes, sizeof bytes),
            "the string is writable guest memory");
    r.check_equal(r.call(Command::PutString,
                         {r.binding().string_address(), sizeof bytes}),
                  krcm::display::kStatusOk, "PUT_STRING stores the byte range");
    r.check_equal_u(r.display().cell(0, 0).code, 'A', "the low byte is its own cell code");
    r.check_equal_u(r.display().cell(0, 1).code, 0x80, "a high byte is its own cell code");
    r.check_equal_u(r.display().cell(0, 2).code, 0xFF, "0xFF is stored as a cell code");
}

// ---- end of input ----------------------------------------------------------------

inline void end_of_input_reports_on_both_input_commands(Runner& r) {
    r.display().close_input();
    r.check(r.display().input_closed(), "the host source is closed");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusEndOfInput,
                  "READ_LINE answers end-of-input after a close");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusEndOfInput,
                  "GET_KEY answers end-of-input after a close");
    r.check_equal(r.call(Command::GetClick), krcm::display::kStatusNotReady,
                  "GET_CLICK is a separate queue and does not report end-of-input");
}

inline void end_of_input_delivers_a_draft_first(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("abc");
    r.display().close_input();
    r.check(r.display().line_ready(), "closing with a non-empty draft completes it");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 3,
                  "the draft is delivered before end-of-input");
    r.check_text(r.read_guest(r.binding().buffer_address(), 3), "abc",
                 "the draft becomes the final line");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusEndOfInput, "the poll after the draft reports end-of-input");
}

inline void end_of_input_cancels_an_empty_draft(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().close_input();
    r.check(!r.display().editor_active(), "closing cancels an empty draft");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusEndOfInput, "the poll reports end-of-input");
}

inline void end_of_input_delivers_a_completed_line_first(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("hi\n");
    r.display().close_input();
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 2,
                  "a line completed before the close is still delivered");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusEndOfInput, "the next poll reports end-of-input");
}

inline void end_of_input_drains_queued_keys(Runner& r) {
    r.display().push_key('A');
    r.display().push_key(krcm::display::kKeyLeft);
    r.display().close_input();
    r.check_equal(r.call(Command::GetKey), 'A', "the oldest queued key drains first");
    r.check_equal(r.call(Command::GetKey), krcm::display::kKeyLeft,
                  "the second queued key drains next");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusEndOfInput,
                  "the drained queue reports end-of-input");
}

inline void end_of_input_leaves_output_and_clicks_alone(Runner& r) {
    r.display().push_click(3, 4, krcm::display::kButtonLeft);
    r.display().close_input();
    std::vector<std::uint32_t> click;
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "a queued click is still delivered after the input close");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 3, "the click row survives the close");
        r.check_equal_u(click[1], 4, "the click column survives the close");
        r.check_equal_u(click[2], krcm::display::kButtonLeft, "the click buttons survive the close");
    }
    r.check_equal(r.call(Command::PutChar, {'Z'}), krcm::display::kStatusOk,
                  "output commands still work with the input closed");
    r.check_equal_u(r.display().cell(0, 0).code, 'Z', "the output reached the screen");
    r.check_equal(r.call(Command::Clear), krcm::display::kStatusOk,
                  "CLEAR still works with the input closed");
    r.check_equal(r.call(Command::SetGrid, {30, 80, 0}), krcm::display::kStatusOk,
                  "SET_GRID still works with the input closed");
}

inline void end_of_input_keeps_argument_validation(Runner& r) {
    r.display().close_input();
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 0}),
                  krcm::display::kStatusBadArgument,
                  "a bad capacity is still bad-argument after the close");
    r.check_equal(r.call(Command::GetClick), krcm::display::kStatusNotReady,
                  "an empty click queue is still not-ready after the close");
}

inline void end_of_input_is_reopened_by_reset(Runner& r) {
    r.display().close_input();
    r.display().reset();
    r.check(!r.display().input_closed(), "reset reopens the input source");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady,
                  "a reopened source lets READ_LINE arm again");
}

// ---- keys ------------------------------------------------------------------------

inline void keys_round_trip_in_order(Runner& r) {
    const std::uint16_t codes[] = {
        'a',        static_cast<std::uint16_t>(0x20),
        static_cast<std::uint16_t>(0x7E), krcm::display::kKeyBackspace,
        krcm::display::kKeyTab,     krcm::display::kKeyEnter,
        krcm::display::kKeyEscape,  krcm::display::kKeyLeft,
        krcm::display::kKeyRight,   krcm::display::kMaximumKeyCode,
    };
    for (const std::uint16_t code : codes) {
        r.display().push_key(code);
    }
    for (const std::uint16_t code : codes) {
        r.check_equal_u(static_cast<std::uint32_t>(r.call(Command::GetKey)), code,
                        "GET_KEY returns the queued key unchanged, oldest first");
    }
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "the queue reports not-ready when empty");
}

inline void keys_are_held_while_an_editor_is_active(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_key('a');
    r.display().push_key(krcm::display::kKeyLeft);
    r.display().push_key('b');
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "an active editor consumes keys instead of queueing them");
    r.display().push_key(krcm::display::kKeyEnter);
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 2,
                  "the edited line is delivered");
    r.check_text(r.read_guest(r.binding().buffer_address(), 2), "ba",
                 "the editor applied the keys it consumed");
}

// ---- clicks ----------------------------------------------------------------------

inline void clicks_round_trip_row_column_and_buttons(Runner& r) {
    r.check_equal(r.call(Command::GetClick), krcm::display::kStatusNotReady,
                  "an empty click queue answers not-ready");
    r.display().push_click(0, 0, 0);
    std::vector<std::uint32_t> click;
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "a queued click answers ok");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 0, "the top-left row is a cell coordinate");
        r.check_equal_u(click[1], 0, "the top-left column is a cell coordinate");
        r.check_equal_u(click[2], 0, "a click with no buttons carries an empty mask");
    }
    const std::uint16_t all = static_cast<std::uint16_t>(
        krcm::display::kButtonLeft | krcm::display::kButtonRight |
        krcm::display::kButtonMiddle);
    r.display().push_click(29, 79, all);
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the second click answers ok");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 29, "the bottom row is delivered unchanged");
        r.check_equal_u(click[1], 79, "the bottom column is delivered unchanged");
        r.check_equal_u(click[2], all, "the three button bits are delivered together");
    }
    r.check_equal(r.call(Command::GetClick), krcm::display::kStatusNotReady,
                  "the queue is empty again");
    // A click does not touch the screen or the key queue.
    r.check_equal_u(r.display().cell(0, 0).code, 0, "a click does not write a cell");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "a click does not queue a key");
}

inline void clicks_queue_in_order(Runner& r) {
    r.display().push_click(1, 2, krcm::display::kButtonLeft);
    r.display().push_click(3, 4, krcm::display::kButtonRight);
    std::vector<std::uint32_t> click;
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the first click answers ok");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 1, "the oldest click is delivered first (row)");
        r.check_equal_u(click[1], 2, "the oldest click is delivered first (column)");
        r.check_equal_u(click[2], krcm::display::kButtonLeft, "the oldest click keeps its buttons");
    }
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the second click answers ok");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 3, "the second click follows the first (row)");
        r.check_equal_u(click[1], 4, "the second click follows the first (column)");
        r.check_equal_u(click[2], krcm::display::kButtonRight,
                        "the second click keeps its buttons");
    }
}

inline void clicks_outside_the_grid_are_delivered_as_queued(Runner& r) {
    // The host front end is trusted to queue cell coordinates; the device stores what it
    // is given and does not clamp it, so the guest sees the host's coordinates unchanged.
    r.display().push_click(200, 300, krcm::display::kButtonMiddle);
    std::vector<std::uint32_t> click;
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "an out-of-grid click is queued and delivered");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 200, "an out-of-grid row is delivered unchanged");
        r.check_equal_u(click[1], 300, "an out-of-grid column is delivered unchanged");
        r.check_equal_u(click[2], krcm::display::kButtonMiddle,
                        "an out-of-grid click keeps its buttons");
    }
}

// ---- grid ------------------------------------------------------------------------

inline void grid_info_reports_the_geometry(Runner& r) {
    std::vector<std::uint32_t> out;
    r.check_equal(r.call_out(Command::Info, {}, out), krcm::display::kStatusOk,
                  "INFO answers ok");
    r.check_equal_u(out.size(), 4, "INFO carries four words");
    if (out.size() == 4) {
        r.check_equal_u(out[0], krcm::display::kAbiVersion,
                        "INFO reports the family ABI version");
        r.check_equal_u(out[1], krcm::display::kDefaultRows, "INFO reports the default rows");
        r.check_equal_u(out[2], krcm::display::kDefaultCols, "INFO reports the default cols");
        r.check_equal_u(out[3], 0, "INFO's reserved word is zero");
    }
}

inline void grid_set_grid_applies_a_resize_and_the_lock(Runner& r) {
    r.check_equal(r.call(Command::SetGrid, {10, 20, 1}), krcm::display::kStatusOk,
                  "SET_GRID applies a valid geometry");
    r.check_equal(r.display().rows(), 10, "the device takes the requested rows");
    r.check_equal(r.display().cols(), 20, "the device takes the requested columns");
    r.check(r.display().grid_locked(), "the device takes the requested lock");
    std::vector<std::uint32_t> out;
    r.check_equal(r.call_out(Command::Info, {}, out), krcm::display::kStatusOk,
                  "INFO answers after SET_GRID");
    if (out.size() == 4) {
        r.check_equal_u(out[1], 10, "INFO reports the resized rows");
        r.check_equal_u(out[2], 20, "INFO reports the resized columns");
    }
    // The lock is advisory: it does not block a later SET_GRID.
    r.check_equal(r.call(Command::SetGrid, {12, 24, 1}), krcm::display::kStatusOk,
                  "a locked grid still accepts a later SET_GRID");
    r.check(r.display().grid_locked(), "the lock survives a same-policy resize");
    r.check_equal(r.call(Command::SetGrid, {12, 24, 0}), krcm::display::kStatusOk,
                  "the guest can always unlock");
    r.check(!r.display().grid_locked(), "the lock is cleared");
}

inline void grid_set_grid_validates_its_arguments(Runner& r) {
    r.check_equal(r.call(Command::SetGrid, {30, 80, 0}), krcm::display::kStatusOk,
                  "the starting geometry is applied");
    r.check_equal(r.call(Command::SetGrid, {0, 20, 0}), krcm::display::kStatusBadArgument,
                  "zero rows are bad-argument");
    r.check_equal(r.display().rows(), 30, "a rejected request leaves the rows alone");
    r.check_equal(r.call(Command::SetGrid, {10, 0, 0}), krcm::display::kStatusBadArgument,
                  "zero columns are bad-argument");
    r.check_equal(r.call(Command::SetGrid, {10, 20, 2}), krcm::display::kStatusBadArgument,
                  "a lock value other than 0/1 is bad-argument");
    r.check(!r.display().grid_locked(), "a rejected lock leaves the lock alone");
    r.check_equal(r.display().rows(), 30, "a rejected geometry leaves the rows alone");
    r.check_equal(r.display().cols(), 80, "a rejected geometry leaves the columns alone");
    // Both 16- and 32-bit blocks can express 32767 and 32767; the product is over the host's
    // 4,000,000-cell limit, which is a bad geometry whatever the block width.
    r.check_equal(r.call(Command::SetGrid, {32767, 32767, 0}),
                  krcm::display::kStatusBadArgument,
                  "a geometry above the host cell limit is bad-argument");
    if (r.binding().wide_block()) {
        r.check_equal(r.call(Command::SetGrid, {40000, 80, 0}),
                      krcm::display::kStatusBadArgument,
                      "a row count above 32767 is bad-argument");
    }
}

inline void grid_resize_preserves_the_overlap(Runner& r) {
    r.check(r.write_guest(r.binding().string_address(), "abc"),
            "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 3}),
                  krcm::display::kStatusOk, "PUT_STRING draws three cells");
    r.check_equal(r.call(Command::SetColor, {0x00112233u, 0x00445566u}),
                  krcm::display::kStatusOk, "SET_COLOR takes effect");
    r.check_equal(r.call(Command::SetGrid, {10, 4, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks the grid");
    r.check_equal_u(r.display().cell(0, 0).code, 'a', "the overlapping cell survives the resize");
    r.check_equal_u(r.display().cell(0, 2).code, 'c', "the whole overlapping run survives");
    // Growing exposes cells: they are blank in the colours current at the resize.
    r.check_equal(r.call(Command::SetGrid, {40, 100, 0}), krcm::display::kStatusOk,
                  "SET_GRID grows the grid");
    r.check_equal_u(r.display().cell(0, 1).code, 'b', "growing keeps the overlap");
    r.check_equal_u(r.display().cell(35, 90).code, 0, "a grown cell starts blank");
    r.check_equal_u(r.display().cell(35, 90).foreground, 0x00112233u,
                    "a grown cell uses the current foreground");
    r.check_equal_u(r.display().cell(35, 90).background, 0x00445566u,
                    "a grown cell uses the current background");
    r.check_equal(r.call(Command::SetGrid, {1, 2, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks to a small grid");
    r.check_equal_u(r.display().cell(0, 0).code, 'a', "the top-left cell survives a small resize");
    r.check_equal_u(r.display().cell(0, 1).code, 'b', "the second cell survives a small resize");
}

inline void grid_resize_cancels_an_active_editor(Runner& r) {
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("ab");
    r.check(r.display().editor_active(), "the editor is active before the resize");
    r.check_equal(r.call(Command::SetGrid, {10, 20, 0}), krcm::display::kStatusOk,
                  "SET_GRID resizes while a line is being edited");
    r.check(!r.display().editor_active(), "a resize cancels the active editor");
    r.check(!r.display().line_ready(), "a cancelled editor leaves no line");
    r.check_equal_u(r.display().cell(0, 0).code, 0, "the cancelled echo is erased");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}),
                  krcm::display::kStatusNotReady, "a later poll arms a fresh editor");
}

inline void grid_resize_clamps_the_cursor(Runner& r) {
    r.check_equal(r.call(Command::Cursor, {28, 78, 0}), krcm::display::kStatusOk,
                  "CURSOR moves near the bottom-right of the default grid");
    r.check_equal(r.call(Command::SetGrid, {10, 4, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks the grid");
    std::vector<std::uint32_t> out;
    r.check_equal(r.call_out(Command::GetCursor, {}, out), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the resize");
    if (out.size() == 3) {
        r.check_equal_u(out[0], 9, "the cursor row is clamped to the new grid");
        r.check_equal_u(out[1], 3, "the cursor column is clamped to the new grid");
        r.check_equal_u(out[2], 0, "the cursor visibility survives the resize");
    }
}

inline void grid_fixed_policy_refuses_a_different_geometry(Runner& r) {
    r.display().set_grid_fixed(true);
    r.check(r.display().grid_fixed(), "the host fixed-grid policy is on");
    r.check_equal(r.call(Command::SetGrid, {10, 20, 0}),
                  krcm::display::kStatusGridFixed,
                  "a different geometry under the fixed policy answers grid-fixed");
    r.check_equal(r.display().rows(), 30, "a grid-fixed refusal leaves the rows alone");
    r.check_equal(r.display().cols(), 80, "a grid-fixed refusal leaves the columns alone");
    r.check(!r.display().grid_locked(), "a grid-fixed refusal leaves the lock alone");
    // A lock-only request at the fixed geometry is still applied.
    r.check_equal(r.call(Command::SetGrid, {30, 80, 1}), krcm::display::kStatusOk,
                  "a same-geometry lock request is applied under the fixed policy");
    r.check(r.display().grid_locked(), "the same-geometry request sets the lock");
    r.check_equal(r.call(Command::SetGrid, {30, 80, 0}), krcm::display::kStatusOk,
                  "a same-geometry unlock is applied under the fixed policy");
    r.check(!r.display().grid_locked(), "the same-geometry request clears the lock");
    // A geometry the host could never satisfy is bad-argument, not a policy refusal.
    r.check_equal(r.call(Command::SetGrid, {0, 80, 0}), krcm::display::kStatusBadArgument,
                  "a bad geometry is bad-argument whatever the policy");
    // Clearing the policy lets the same request through.
    r.display().set_grid_fixed(false);
    r.check_equal(r.call(Command::SetGrid, {10, 20, 0}), krcm::display::kStatusOk,
                  "the geometry is applied once the fixed policy is cleared");
}

inline void grid_host_resize_is_visible_to_the_guest(Runner& r) {
    r.check(r.display().resize(12, 40), "the host front end resizes the device");
    std::vector<std::uint32_t> out;
    r.check_equal(r.call_out(Command::Info, {}, out), krcm::display::kStatusOk,
                  "INFO answers after a host resize");
    if (out.size() == 4) {
        r.check_equal_u(out[1], 12, "the guest observes the host's new rows");
        r.check_equal_u(out[2], 40, "the guest observes the host's new columns");
    }
    r.check_equal(r.call(Command::SetGrid, {30, 80, 0}), krcm::display::kStatusOk,
                  "the guest can resize after a host resize");
    // The lock is advisory at this layer: the device still takes a host resize, and the
    // guest's lock flag survives it. A window front end decides what to do with the lock.
    r.check_equal(r.call(Command::SetGrid, {30, 80, 1}), krcm::display::kStatusOk,
                  "the guest locks the grid");
    r.check(r.display().resize(20, 60), "a host resize is accepted while the grid is locked");
    r.check(r.display().grid_locked(), "the guest's lock flag survives a host resize");
    r.check_equal(r.display().rows(), 20, "the host resize changes the rows");
    r.check_equal(r.display().cols(), 60, "the host resize changes the columns");
}

inline void a_malformed_block_is_a_status_not_a_trap(Runner& r) {
    // A known command with the wrong block length is bad-argument, not a trap.
    const std::uint32_t expected = r.binding().block_bytes(Command::Info);
    const std::uint32_t block = r.binding().block_address();
    r.check_equal(r.raw(Command::Info, block, expected - 1),
                  krcm::display::kStatusBadArgument,
                  "a block shorter than INFO's is bad-argument");
    r.check_equal(r.raw(Command::Info, block, expected + 1),
                  krcm::display::kStatusBadArgument,
                  "a block longer than INFO's is bad-argument");
    // An unknown command answers unknown-command, not a wrap or a fault.
    r.check_equal(r.raw(static_cast<Command>(0xFF), block, expected),
                  krcm::display::kStatusUnknownCommand,
                  "an unknown command answers unknown-command");
}

inline void a_bad_guest_range_is_a_status_not_a_fault(Runner& r) {
    // An unaddressable guest buffer is bad-argument, never a fault (docs/display-abi.md §5.1).
    r.check_equal(r.call(Command::PutString, {0, 4}),
                  krcm::display::kStatusBadArgument,
                  "PUT_STRING from the null page is bad-argument");
    r.check_equal(r.call(Command::ReadLine, {0, 16}),
                  krcm::display::kStatusBadArgument,
                  "READ_LINE to the null page is bad-argument");
    // Argument validation runs before the command: a bad capacity is bad-argument even at
    // an unaddressable buffer, and nothing is armed.
    r.check_equal(r.call(Command::ReadLine, {0, 0}),
                  krcm::display::kStatusBadArgument,
                  "a bad capacity is bad-argument");
    r.check(!r.display().editor_active(), "a rejected READ_LINE does not arm the editor");
}

}  // namespace cases

inline const std::vector<Case>& all_cases() {
    static const std::vector<Case> table = {
        {"line editor: arms on the first poll", cases::line_editor_arms_on_the_first_poll},
        {"line editor: echoes typing and completes", cases::line_editor_echoes_typing_and_completes},
        {"line editor: backspace and arrows edit",
         cases::line_editor_backspace_and_arrows_edit},
        {"line editor: ignored keys are consumed",
         cases::line_editor_ignores_keys_it_does_not_handle},
        {"line editor: Enter moves the cursor on", cases::line_editor_enter_moves_the_cursor_on},
        {"line editor: Escape cancels", cases::line_editor_escape_cancels},
        {"line editor: caps the line at capacity", cases::line_editor_caps_the_line_at_capacity},
        {"line editor: delivers only when the buffer fits",
         cases::line_editor_delivers_only_when_the_buffer_fits},
        {"line editor: prefill seeds the draft", cases::line_editor_prefill_seeds_the_draft},
        {"line editor: rejects a bad prefill", cases::line_editor_rejects_a_bad_prefill},
        {"line editor: guest strings are byte oriented", cases::guest_strings_are_byte_oriented},
        {"EOF: both input commands report end-of-input",
         cases::end_of_input_reports_on_both_input_commands},
        {"EOF: delivers a draft first", cases::end_of_input_delivers_a_draft_first},
        {"EOF: cancels an empty draft", cases::end_of_input_cancels_an_empty_draft},
        {"EOF: delivers a completed line first",
         cases::end_of_input_delivers_a_completed_line_first},
        {"EOF: drains queued keys", cases::end_of_input_drains_queued_keys},
        {"EOF: leaves output and clicks alone",
         cases::end_of_input_leaves_output_and_clicks_alone},
        {"EOF: keeps argument validation", cases::end_of_input_keeps_argument_validation},
        {"EOF: reset reopens the source", cases::end_of_input_is_reopened_by_reset},
        {"keys: round-trip in order", cases::keys_round_trip_in_order},
        {"keys: are held while an editor is active", cases::keys_are_held_while_an_editor_is_active},
        {"clicks: round-trip row, column and buttons",
         cases::clicks_round_trip_row_column_and_buttons},
        {"clicks: queue in order", cases::clicks_queue_in_order},
        {"clicks: outside the grid are delivered as queued",
         cases::clicks_outside_the_grid_are_delivered_as_queued},
        {"grid: INFO reports the geometry", cases::grid_info_reports_the_geometry},
        {"grid: SET_GRID applies a resize and the lock",
         cases::grid_set_grid_applies_a_resize_and_the_lock},
        {"grid: SET_GRID validates its arguments", cases::grid_set_grid_validates_its_arguments},
        {"grid: resize preserves the overlap", cases::grid_resize_preserves_the_overlap},
        {"grid: resize cancels an active editor", cases::grid_resize_cancels_an_active_editor},
        {"grid: resize clamps the cursor", cases::grid_resize_clamps_the_cursor},
        {"grid: fixed policy refuses a different geometry",
         cases::grid_fixed_policy_refuses_a_different_geometry},
        {"grid: host resize is visible to the guest",
         cases::grid_host_resize_is_visible_to_the_guest},
        {"ABI: a malformed block is a status", cases::a_malformed_block_is_a_status_not_a_trap},
        {"ABI: a bad guest range is a status", cases::a_bad_guest_range_is_a_status_not_a_fault},
    };
    return table;
}

// Runs one case against a binding, resetting it first so cases are independent.
inline Outcome run_case(Binding& binding, const Case& test) {
    binding.reset();
    Outcome outcome;
    Runner runner(binding, outcome);
    test.run(runner);
    return outcome;
}

}  // namespace display_parity
