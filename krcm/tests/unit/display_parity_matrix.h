#pragma once

// The cross-VM display-parity matrix.
//
// One behavioural table for the display family's guest binding (docs/display-abi.md):
// line editor, end of input, keys, clicks, the grid and — since ABI version 4 — the active
// viewport, plus — since ABI version 5 — the absolute range-colour commands. A
// VM's suite supplies a Binding
// over its own hypercall front end (the guest block marshalling and the guest memory
// map) plus the shared TextDisplay it drives; the matrix then asserts the documented
// family behaviour through that binding. The same case list therefore runs on kr32, kr216,
// kr232 and on the reference service binding in krcm's own suite, so a binding that drifts
// fails at the case that names the rule, and nothing is asserted twice with two meanings.
//
// The viewport cases marshal their four-field block themselves (Runner::viewport_command)
// in the binding's own word width, so kr216's four 16-bit words and the 32-bit bindings'
// four 32-bit words are both exercised end to end, including GET_VIEWPORT's output block.
// The range-colour cases use the binding's canonical-field exercise path; the kr216 binding
// splits the 32-bit colour into the low and high words of its 12-byte layout.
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

    // The v4 viewport commands carry an exact block: SET_VIEWPORT writes four canonical
    // fields (row, col, rows, cols), GET_VIEWPORT returns the same four, RESET_VIEWPORT
    // carries none. The matrix marshals that block into the binding's guest memory itself —
    // four little-endian 32-bit words on a 32-bit binding, four zero-extended 16-bit words
    // on kr216 (its four-field 16-bit layout) — and reads the answer back the same way, so
    // both guest layouts are covered end to end. `out`, when given, receives the four
    // canonical out fields read back from the guest block.
    std::int32_t viewport_command(Command command, std::vector<std::uint32_t> fields = {},
                                  std::vector<std::uint32_t>* out = nullptr) {
        const std::uint32_t word_bytes = binding_.wide_block() ? 4u : 2u;
        const std::size_t wanted = out != nullptr ? 4u : 0u;
        const std::size_t words = fields.size() > wanted ? fields.size() : wanted;
        const std::uint32_t base = binding_.block_address();
        for (std::size_t index = 0; index < words; ++index) {
            const std::uint32_t value = index < fields.size() ? fields[index] : 0u;
            std::uint8_t bytes[4] = {};
            for (std::uint32_t byte = 0; byte < word_bytes; ++byte) {
                bytes[byte] = static_cast<std::uint8_t>((value >> (8u * byte)) & 0xFFu);
            }
            if (!binding_.write_guest(base + static_cast<std::uint32_t>(index) * word_bytes,
                                      bytes, word_bytes)) {
                return krcm::display::kStatusBadArgument;
            }
        }
        const std::int32_t status = binding_.execute_raw(
            command, base, static_cast<std::uint32_t>(words * word_bytes));
        if (out != nullptr) {
            out->assign(4, 0);
            for (std::size_t index = 0; index < 4; ++index) {
                std::uint8_t bytes[4] = {};
                if (!binding_.read_guest(
                        base + static_cast<std::uint32_t>(index) * word_bytes,
                        bytes, word_bytes)) {
                    continue;
                }
                std::uint32_t value = 0;
                for (std::uint32_t byte = 0; byte < word_bytes; ++byte) {
                    value |= static_cast<std::uint32_t>(bytes[byte]) << (8u * byte);
                }
                (*out)[index] = value;
            }
        }
        return status;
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

inline void out_of_range_keys_are_not_queued(Runner& r) {
    // Codes above the ABI's 0x0000-0x7FFE key range are refused when queued, so they
    // neither answer GET_KEY nor consume a poll ahead of a valid key.
    r.display().push_key(
        static_cast<std::uint16_t>(krcm::display::kMaximumKeyCode + 1));
    r.display().push_key(static_cast<std::uint16_t>(0xFFFF));
    r.display().push_key('A');
    r.check_equal(r.call(Command::GetKey), 'A',
                  "out-of-range codes do not sit ahead of a valid key");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "the queue is empty after the one valid key");
    // The top of the range is still a valid key.
    r.display().push_key(krcm::display::kMaximumKeyCode);
    r.check_equal(r.call(Command::GetKey), krcm::display::kMaximumKeyCode,
                  "kMaximumKeyCode still round-trips");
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

// ---- viewport (v4) ---------------------------------------------------------------

// GET_VIEWPORT and compare the four absolute fields with `expected`.
inline void expect_viewport(Runner& r, const std::vector<std::uint32_t>& expected,
                            const std::string& what) {
    std::vector<std::uint32_t> viewport;
    r.check_equal(r.viewport_command(Command::GetViewport, {}, &viewport),
                  krcm::display::kStatusOk, what + ": GET_VIEWPORT answers ok");
    r.check_equal_u(viewport.size(), 4, what + ": GET_VIEWPORT carries four fields");
    if (viewport.size() == 4 && expected.size() == 4) {
        r.check_equal_u(viewport[0], expected[0], what + ": row");
        r.check_equal_u(viewport[1], expected[1], what + ": column");
        r.check_equal_u(viewport[2], expected[2], what + ": rows");
        r.check_equal_u(viewport[3], expected[3], what + ": columns");
    }
}

// The matrix often names absolute screen cells when checking where output lands. These
// helpers convert such a cell to the viewport-relative coordinates the guest ABI takes,
// or convert an expected absolute cell back to the relative coordinate GET_CURSOR returns.
inline std::uint32_t relative_row(Runner& r, std::uint32_t absolute_row) {
    return absolute_row - r.display().viewport().row;
}

inline std::uint32_t relative_col(Runner& r, std::uint32_t absolute_col) {
    return absolute_col - r.display().viewport().col;
}

inline std::int32_t cursor_at_absolute(Runner& r, std::uint32_t row, std::uint32_t col,
                                       std::uint32_t visible = 1) {
    const krcm::display::Viewport viewport = r.display().viewport();
    return r.call(Command::Cursor, {row - viewport.row, col - viewport.col, visible});
}

// Moves the cursor to absolute screen cell (row, col) and stores `code` there. Used to
// place the outside markers before the viewport narrows, so the rectangle's own writes
// can be checked for leaving them alone.
inline void mark_cell(Runner& r, std::uint32_t row, std::uint32_t col, std::uint32_t code) {
    r.check_equal(cursor_at_absolute(r, row, col), krcm::display::kStatusOk,
                  "CURSOR moves to a marker cell");
    r.check_equal(r.call(Command::PutChar, {code}), krcm::display::kStatusOk,
                  "PUT_CHAR writes a marker cell");
}

inline void viewport_defaults_to_the_full_grid(Runner& r) {
    expect_viewport(r, {0, 0, krcm::display::kDefaultRows, krcm::display::kDefaultCols},
                    "the default viewport is the full grid");
    std::vector<std::uint32_t> info;
    r.check_equal(r.call_out(Command::Info, {}, info), krcm::display::kStatusOk,
                  "INFO answers on a fresh display");
    if (info.size() == 4) {
        r.check_equal_u(info[1], krcm::display::kDefaultRows,
                        "INFO still reports the full grid rows");
        r.check_equal_u(info[2], krcm::display::kDefaultCols,
                        "INFO still reports the full grid columns");
    }
}

inline void viewport_set_round_trips_absolute_cells(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies a rectangle inside the grid");
    expect_viewport(r, {5, 7, 10, 20}, "after SET_VIEWPORT");
    // The rectangle is in absolute screen cells. Cursor coordinates are relative
    // to it, so the cursor that was at (0, 0) on the full grid is still (0, 0)
    // on the new surface, while INFO reports the full grid.
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after SET_VIEWPORT");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "GET_CURSOR reports the viewport-relative row");
        r.check_equal_u(cursor[1], 0, "GET_CURSOR reports the viewport-relative column");
        r.check_equal_u(cursor[2], 1, "the cursor stays visible");
    }
    std::vector<std::uint32_t> info;
    r.check_equal(r.call_out(Command::Info, {}, info), krcm::display::kStatusOk,
                  "INFO answers after SET_VIEWPORT");
    if (info.size() == 4) {
        r.check_equal_u(info[1], krcm::display::kDefaultRows, "INFO still reports the grid rows");
        r.check_equal_u(info[2], krcm::display::kDefaultCols, "INFO still reports the grid columns");
    }
    r.check_equal(r.viewport_command(Command::ResetViewport), krcm::display::kStatusOk,
                  "RESET_VIEWPORT applies");
    expect_viewport(r, {0, 0, krcm::display::kDefaultRows, krcm::display::kDefaultCols},
                    "after RESET_VIEWPORT");
}

inline void viewport_invalid_set_leaves_the_rectangle_unchanged(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "the starting rectangle is applied");
    r.check_equal(r.call(Command::Cursor, {6, 8, 1}), krcm::display::kStatusOk,
                  "CURSOR places the cursor inside the rectangle");
    const std::vector<std::vector<std::uint32_t>> invalid = {
        {5, 7, 0, 20},    // zero rows
        {5, 7, 10, 0},    // zero columns
        {30, 0, 1, 10},   // row at the grid height
        {0, 80, 1, 10},   // column at the grid width
        {25, 7, 10, 20},  // row extent past the grid
        {5, 75, 10, 20},  // column extent past the grid
    };
    for (const auto& fields : invalid) {
        r.check_equal(r.viewport_command(Command::SetViewport, fields),
                      krcm::display::kStatusBadArgument,
                      "a zero-extent or out-of-grid rectangle is bad-argument");
    }
    if (r.binding().wide_block()) {
        r.check_equal(r.viewport_command(Command::SetViewport, {0, 0, 0x10000u, 80}),
                      krcm::display::kStatusBadArgument,
                      "a row count above the 16-bit field bound is bad-argument");
        r.check_equal(r.viewport_command(Command::SetViewport, {0, 0, 1, 0x10000u}),
                      krcm::display::kStatusBadArgument,
                      "a column count above the 16-bit field bound is bad-argument");
    }
    expect_viewport(r, {5, 7, 10, 20}, "after every rejected SET_VIEWPORT");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the rejected calls");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 6, "a rejected SET_VIEWPORT leaves the cursor row alone");
        r.check_equal_u(cursor[1], 8, "a rejected SET_VIEWPORT leaves the cursor column alone");
    }
}

inline void viewport_identical_set_keeps_the_editor(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {2, 3, 5, 10}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.check_equal(r.call(Command::Cursor, {2, 4, 1}), krcm::display::kStatusOk,
                  "CURSOR places the cursor inside the rectangle");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("ab");
    r.check(r.display().editor_active(), "the editor is active before the identical set");
    r.check_equal(r.viewport_command(Command::SetViewport, {2, 3, 5, 10}),
                  krcm::display::kStatusOk, "an identical SET_VIEWPORT answers ok");
    r.check(r.display().editor_active(), "an identical SET_VIEWPORT is a no-op for the editor");
    r.check_equal_u(r.display().cell(4, 7).code, 'a', "the draft echo survives the identical set");
    r.check_equal_u(r.display().cell(4, 8).code, 'b', "the whole echo survives the identical set");
    r.check_equal_u(r.display().pending_line_length(), 0,
                    "no line is completed by the identical set");
    r.display().push_text("\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 2,
                  "the edited line is still delivered after the identical set");
    r.check_text(r.read_guest(r.binding().buffer_address(), 2), "ab",
                 "the delivered line holds the draft");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the delivery");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 3, "Enter advances the cursor row inside the rectangle");
        r.check_equal_u(cursor[1], 0, "Enter returns to viewport-relative column zero");
    }
}

inline void viewport_changed_set_cancels_the_editor_and_preserves_the_relative_cursor(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {2, 3, 5, 10}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.check_equal(cursor_at_absolute(r, 5, 8), krcm::display::kStatusOk,
                  "CURSOR places the cursor inside the rectangle");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("ab");
    r.check(r.display().editor_active(), "the editor is active before the change");
    r.check_equal(r.viewport_command(Command::SetViewport, {4, 5, 10, 20}),
                  krcm::display::kStatusOk, "a different rectangle is applied");
    r.check(!r.display().editor_active(), "a changed SET_VIEWPORT cancels the active editor");
    r.check(!r.display().line_ready(), "the cancelled editor leaves no line");
    r.check_equal_u(r.display().cell(5, 8).code, 0, "the cancelled echo is erased");
    r.check_equal_u(r.display().cell(5, 9).code, 0, "the whole cancelled echo is erased");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the change");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 3, "the cursor keeps its relative row after the move");
        r.check_equal_u(cursor[1], 5, "the cursor keeps its relative column after the move");
    }
    // Shrinking to a 4x4 rectangle clamps the relative column while keeping the
    // in-range relative row.
    r.check_equal(r.viewport_command(Command::SetViewport, {0, 0, 4, 4}),
                  krcm::display::kStatusOk, "a smaller rectangle is applied");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the shrink");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 3, "an in-range relative row survives the shrink");
        r.check_equal_u(cursor[1], 3, "the cursor clamps to the smaller rectangle's last column");
    }
}

inline void viewport_cursor_is_checked_and_reported_relative(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.check_equal(r.call(Command::Cursor, {0, 0, 1}), krcm::display::kStatusOk,
                  "CURSOR accepts the rectangle's top-left cell");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "GET_CURSOR reports the relative row");
        r.check_equal_u(cursor[1], 0, "GET_CURSOR reports the relative column");
        r.check_equal_u(cursor[2], 1, "GET_CURSOR reports visibility");
    }
    r.check_equal(r.call(Command::Cursor, {10, 0, 1}), krcm::display::kStatusBadArgument,
                  "CURSOR rejects a row at the viewport height");
    r.check_equal(r.call(Command::Cursor, {0, 20, 1}), krcm::display::kStatusBadArgument,
                  "CURSOR rejects a column at the viewport width");
    r.check_equal(r.call(Command::Cursor, {10, 20, 1}), krcm::display::kStatusBadArgument,
                  "CURSOR rejects a position past both viewport extents");
    r.check_equal(r.call(Command::Cursor, {9, 19, 1}), krcm::display::kStatusOk,
                  "CURSOR accepts the rectangle's bottom-right cell");
    r.check_equal(r.call(Command::Cursor, {9, 19, 2}), krcm::display::kStatusBadArgument,
                  "CURSOR still rejects a visibility outside 0/1");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers at the bottom-right");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 9, "the bottom-right row is relative");
        r.check_equal_u(cursor[1], 19, "the bottom-right column is relative");
        r.check_equal_u(cursor[2], 1, "the rejected visibility left the cursor visible");
    }
    r.check_equal(r.call(Command::Cursor, {9, 19, 0}), krcm::display::kStatusOk,
                  "CURSOR hides the cursor at the bottom-right");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after hiding");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[2], 0, "GET_CURSOR reports the hidden flag");
    }
    // Moving the rectangle keeps the cursor's relative cell; shrinking clamps
    // only the relative coordinate that no longer fits.
    r.check_equal(r.viewport_command(Command::SetViewport, {8, 9, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT moves the rectangle");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the move");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 9, "the relative row moves with the rectangle");
        r.check_equal_u(cursor[1], 19, "the relative column moves with the rectangle");
    }
    r.check_equal(r.viewport_command(Command::SetViewport, {8, 9, 5, 10}),
                  krcm::display::kStatusOk, "SET_VIEWPORT shrinks the rectangle");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the shrink");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 4, "the relative row clamps to the smaller viewport");
        r.check_equal_u(cursor[1], 9, "the relative column clamps to the smaller viewport");
    }
    r.check_equal(r.viewport_command(Command::ResetViewport), krcm::display::kStatusOk,
                  "RESET_VIEWPORT applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after reset");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 4, "RESET_VIEWPORT keeps the relative row");
        r.check_equal_u(cursor[1], 9, "RESET_VIEWPORT keeps the relative column");
    }
}

inline void viewport_clear_blanks_only_the_rectangle(Runner& r) {
    // Markers above, below, left and right of the rectangle on the full grid first.
    mark_cell(r, 0, 0, 'o');
    mark_cell(r, 4, 7, 'T');
    mark_cell(r, 5, 6, 'L');
    mark_cell(r, 5, 13, 'R');
    mark_cell(r, 9, 7, 'B');
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 4, 6}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 5..8, columns 7..12");
    r.check_equal(cursor_at_absolute(r, 5, 7), krcm::display::kStatusOk,
                  "CURSOR places the cursor at the rectangle's top-left");
    r.check(r.write_guest(r.binding().string_address(), "abcd"),
            "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 4}),
                  krcm::display::kStatusOk, "PUT_STRING writes inside the rectangle");
    mark_cell(r, 8, 11, 'X');
    r.check_equal(r.call(Command::SetColor, {0x00112233u, 0x00445566u}),
                  krcm::display::kStatusOk, "SET_COLOR takes effect");
    r.check_equal(r.call(Command::Clear), krcm::display::kStatusOk, "CLEAR applies");
    r.check_equal_u(r.display().cell(5, 7).code, 0, "CLEAR blanks the rectangle's first cell");
    r.check_equal_u(r.display().cell(5, 10).code, 0, "CLEAR blanks the rest of the rectangle row");
    r.check_equal_u(r.display().cell(8, 11).code, 0, "CLEAR blanks the rectangle's last written cell");
    r.check_equal_u(r.display().cell(8, 12).code, 0, "CLEAR blanks the rectangle's last column");
    r.check_equal_u(r.display().cell(5, 7).foreground, 0x00112233u,
                    "CLEAR paints the rectangle with the current foreground");
    r.check_equal_u(r.display().cell(5, 7).background, 0x00445566u,
                    "CLEAR paints the rectangle with the current background");
    r.check_equal_u(r.display().cell(0, 0).code, 'o',
                    "CLEAR leaves the screen above the rectangle untouched");
    r.check_equal_u(r.display().cell(4, 7).code, 'T',
                    "CLEAR leaves the row above the rectangle untouched");
    r.check_equal_u(r.display().cell(5, 6).code, 'L',
                    "CLEAR leaves the column left of the rectangle untouched");
    r.check_equal_u(r.display().cell(5, 13).code, 'R',
                    "CLEAR leaves the column right of the rectangle untouched");
    r.check_equal_u(r.display().cell(9, 7).code, 'B',
                    "CLEAR leaves the row below the rectangle untouched");
    r.check_equal_u(r.display().cell(5, 6).background, krcm::display::kDefaultBackground,
                    "an outside cell keeps the colours it was written with");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after CLEAR");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "CLEAR homes the relative cursor row");
        r.check_equal_u(cursor[1], 0, "CLEAR homes the relative cursor column");
    }
    // CLEAR cancels an active editor, erasing its echo, and still homes the
    // cursor to the viewport origin.
    r.check_equal(cursor_at_absolute(r, 6, 8), krcm::display::kStatusOk,
                  "CURSOR places the arming cell inside the rectangle");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms before CLEAR");
    r.display().push_text("zz");
    r.check(r.display().editor_active(), "the editor is active before CLEAR");
    r.check_equal(r.call(Command::Clear), krcm::display::kStatusOk, "CLEAR cancels the editor");
    r.check(!r.display().editor_active(), "a clear cancels the active line editor");
    r.check(!r.display().line_ready(), "the cancelled editor leaves no completed line");
    r.check_equal_u(r.display().cell(6, 8).code, 0, "CLEAR erases the editor echo");
    r.check_equal_u(r.display().cell(6, 9).code, 0, "CLEAR erases the whole editor echo");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the editor-cancelling CLEAR");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "CLEAR still homes the relative row after an editor");
        r.check_equal_u(cursor[1], 0, "CLEAR still homes the relative column after an editor");
    }
}

inline void viewport_put_wraps_at_the_rectangle_edge(Runner& r) {
    mark_cell(r, 3, 4, 'L');
    mark_cell(r, 3, 9, 'R');
    r.check_equal(r.viewport_command(Command::SetViewport, {3, 5, 3, 4}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 3..5, columns 5..8");
    r.check_equal(cursor_at_absolute(r, 3, 5), krcm::display::kStatusOk,
                  "CURSOR places the cursor at the rectangle's top-left");
    r.check(r.write_guest(r.binding().string_address(), "abcdef"),
            "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 6}),
                  krcm::display::kStatusOk, "PUT_STRING writes six cells");
    r.check_equal_u(r.display().cell(3, 5).code, 'a', "the first byte lands on the rectangle's first row");
    r.check_equal_u(r.display().cell(3, 8).code, 'd', "the fourth byte lands on the rectangle's last column");
    r.check_equal_u(r.display().cell(4, 5).code, 'e', "the fifth byte wraps to the next row at the left edge");
    r.check_equal_u(r.display().cell(4, 6).code, 'f', "the sixth byte follows on the wrapped row");
    r.check_equal_u(r.display().cell(3, 4).code, 'L',
                    "the marker just left of the rectangle survives the wrap");
    r.check_equal_u(r.display().cell(3, 9).code, 'R',
                    "the marker just right of the rectangle survives the wrap");
    r.check_equal_u(r.display().cell(4, 4).code, 0,
                    "the wrap does not write the column left of the rectangle");
    r.check_equal_u(r.display().cell(2, 6).code, 0,
                    "the wrap does not write the row above the rectangle");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the wrap");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 1, "the wrap leaves the relative cursor on the wrapped row");
        r.check_equal_u(cursor[1], 2, "the wrap leaves the relative cursor after the last byte");
    }
}

inline void viewport_scroll_stays_inside_the_rectangle(Runner& r) {
    // Markers on each side, including left/right on the rows the scroll will move.
    mark_cell(r, 3, 3, 'T');
    mark_cell(r, 4, 2, 'L');
    mark_cell(r, 4, 8, 'R');
    mark_cell(r, 7, 3, 'B');
    r.check_equal(r.viewport_command(Command::SetViewport, {4, 3, 3, 5}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 4..6, columns 3..7");
    r.check_equal(cursor_at_absolute(r, 4, 3), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "r4"), "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 2}),
                  krcm::display::kStatusOk, "row 4 is written");
    r.check_equal(cursor_at_absolute(r, 5, 3), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "r5"), "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 2}),
                  krcm::display::kStatusOk, "row 5 is written");
    r.check_equal(cursor_at_absolute(r, 6, 3), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "last"), "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 4}),
                  krcm::display::kStatusOk, "the bottom row is written");
    // 'X' fills the bottom-right cell; its advance scrolls the rectangle up one row.
    r.check_equal(r.call(Command::PutChar, {'X'}), krcm::display::kStatusOk,
                  "PUT_CHAR writes the rectangle's bottom-right cell");
    r.check_equal_u(r.display().cell(4, 3).code, 'r', "the scroll moved row 5 to row 4");
    r.check_equal_u(r.display().cell(4, 4).code, '5', "the whole row 5 moved to row 4");
    r.check_equal_u(r.display().cell(4, 5).code, 0, "row 4 has only the moved row's cells");
    r.check_equal_u(r.display().cell(5, 3).code, 'l', "the scroll moved row 6 to row 5");
    r.check_equal_u(r.display().cell(5, 6).code, 't', "the bottom row's text moved up");
    r.check_equal_u(r.display().cell(5, 7).code, 'X', "the bottom-right byte moved up with its row");
    r.check_equal_u(r.display().cell(6, 3).code, 0, "the scroll blanked the old bottom row");
    r.check_equal_u(r.display().cell(6, 7).code, 0, "the old bottom row is blank to the right edge");
    r.check_equal_u(r.display().cell(3, 3).code, 'T', "the scroll left the row above untouched");
    r.check_equal_u(r.display().cell(4, 2).code, 'L',
                    "the scroll left the column left of the rectangle untouched");
    r.check_equal_u(r.display().cell(4, 8).code, 'R',
                    "the scroll left the column right of the rectangle untouched");
    r.check_equal_u(r.display().cell(7, 3).code, 'B', "the scroll left the row below untouched");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the scroll");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 2, "the scroll leaves the relative cursor on the bottom row");
        r.check_equal_u(cursor[1], 0, "the scroll returns the relative cursor to column zero");
    }
}

inline void viewport_controls_are_relative_to_the_rectangle(Runner& r) {
    mark_cell(r, 0, 5, 'T');
    mark_cell(r, 1, 4, 'L');
    mark_cell(r, 1, 15, 'R');
    mark_cell(r, 3, 5, 'B');
    r.check_equal(r.viewport_command(Command::SetViewport, {1, 5, 2, 10}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 1..2, columns 5..14");
    std::vector<std::uint32_t> cursor;
    // Tab stops are at offsets 8 and 16 from the rectangle's left edge, not from column 0.
    r.check_equal(cursor_at_absolute(r, 1, 5), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::PutChar, {krcm::display::kKeyTab}), krcm::display::kStatusOk,
                  "a tab from the rectangle's left edge applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the first tab");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "the first tab stays on the relative row");
        r.check_equal_u(cursor[1], 8, "the first tab stops eight columns from the rectangle's left edge");
    }
    r.check_equal(r.call(Command::PutChar, {krcm::display::kKeyTab}), krcm::display::kStatusOk,
                  "a tab from the last stop applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the second tab");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 1, "a tab past the right edge wraps to the next relative row");
        r.check_equal_u(cursor[1], 0, "the wrapped tab returns to viewport-relative column zero");
    }
    // Backspace never crosses the left edge; CR returns to it; LF goes to the next row.
    r.check_equal(cursor_at_absolute(r, 1, 5), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::PutChar, {krcm::display::kKeyBackspace}), krcm::display::kStatusOk,
                  "Backspace at the rectangle's left edge applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after Backspace");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[1], 0, "Backspace stops at viewport-relative column zero");
    }
    r.check_equal(cursor_at_absolute(r, 1, 9), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::PutChar, {0x0D}), krcm::display::kStatusOk,
                  "Carriage return applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after carriage return");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "carriage return stays on the relative row");
        r.check_equal_u(cursor[1], 0, "carriage return moves to viewport-relative column zero");
    }
    r.check_equal(cursor_at_absolute(r, 1, 9), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::PutChar, {0x0A}), krcm::display::kStatusOk, "Line feed applies");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after line feed");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 1, "line feed moves to the next relative row");
        r.check_equal_u(cursor[1], 0, "line feed moves to viewport-relative column zero");
    }
    // PUT_STRING follows the same rules: a tab lands on the relative stop and 'X' is stored
    // there; an embedded CR repositions the bytes that follow it.
    r.check_equal(cursor_at_absolute(r, 2, 5), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "\tX"),
            "the control string is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 2}),
                  krcm::display::kStatusOk, "PUT_STRING applies a tab");
    r.check_equal_u(r.display().cell(2, 13).code, 'X', "the byte after the tab lands on the relative stop");
    r.check_equal_u(r.display().cell(2, 12).code, 0, "the tab leaves the skipped cells blank");
    r.check_equal(cursor_at_absolute(r, 1, 5), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "ab\rcd"),
            "the control string is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 5}),
                  krcm::display::kStatusOk, "PUT_STRING applies an embedded carriage return");
    r.check_equal_u(r.display().cell(1, 5).code, 'c', "the bytes after CR start at the rectangle's left edge");
    r.check_equal_u(r.display().cell(1, 6).code, 'd', "the bytes after CR continue on the same row");
    r.check_equal_u(r.display().cell(1, 7).code, 0, "the embedded CR leaves the row's rest blank");
    r.check_equal_u(r.display().cell(0, 5).code, 'T', "the controls left the row above untouched");
    r.check_equal_u(r.display().cell(1, 4).code, 'L', "the controls left the column left untouched");
    r.check_equal_u(r.display().cell(1, 15).code, 'R', "the controls left the column right untouched");
    r.check_equal_u(r.display().cell(3, 5).code, 'B', "the controls left the row below untouched");
}

inline void viewport_clear_cells_and_to_eol_clip_at_the_rectangle_edge(Runner& r) {
    mark_cell(r, 2, 3, 'L');
    mark_cell(r, 2, 10, 'R');
    mark_cell(r, 3, 6, 'D');
    r.check_equal(r.viewport_command(Command::SetViewport, {2, 4, 3, 6}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 2..4, columns 4..9");
    r.check_equal(cursor_at_absolute(r, 2, 4), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.write_guest(r.binding().string_address(), "abcdef"),
            "the text is writable guest memory");
    r.check_equal(r.call(Command::PutString, {r.binding().string_address(), 6}),
                  krcm::display::kStatusOk, "the rectangle row is filled");
    // CLEAR_CELLS from column 6 erases two cells and stops; the cursor does not move.
    r.check_equal(cursor_at_absolute(r, 2, 6), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::ClearCells, {2}), krcm::display::kStatusOk,
                  "CLEAR_CELLS with an in-row count applies");
    r.check_equal_u(r.display().cell(2, 6).code, 0, "CLEAR_CELLS blanks its first cell");
    r.check_equal_u(r.display().cell(2, 7).code, 0, "CLEAR_CELLS blanks its second cell");
    r.check_equal_u(r.display().cell(2, 5).code, 'b', "CLEAR_CELLS leaves the cell before its span");
    r.check_equal_u(r.display().cell(2, 8).code, 'e', "CLEAR_CELLS leaves the cell after its span");
    r.check_equal_u(r.display().cell(2, 3).code, 'L', "CLEAR_CELLS leaves the column left of the rectangle");
    r.check_equal_u(r.display().cell(2, 10).code, 'R', "CLEAR_CELLS leaves the column right of the rectangle");
    // CLEAR_TO_EOL from column 8 clips at the rectangle's right edge (column 9).
    r.check_equal(cursor_at_absolute(r, 2, 8), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::ClearToEol), krcm::display::kStatusOk,
                  "CLEAR_TO_EOL applies");
    r.check_equal_u(r.display().cell(2, 8).code, 0, "CLEAR_TO_EOL blanks from the cursor");
    r.check_equal_u(r.display().cell(2, 9).code, 0, "CLEAR_TO_EOL clips at the rectangle's right edge");
    r.check_equal_u(r.display().cell(2, 10).code, 'R',
                    "CLEAR_TO_EOL leaves the column right of the rectangle");
    r.check_equal_u(r.display().cell(2, 4).code, 'a', "CLEAR_TO_EOL leaves the cells before the cursor");
    // An unbounded count clips at the same right edge and never leaves the row.
    r.check_equal(cursor_at_absolute(r, 2, 4), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::ClearCells, {0xFFFFu}), krcm::display::kStatusOk,
                  "CLEAR_CELLS with a large count clips and succeeds");
    r.check_equal_u(r.display().cell(2, 4).code, 0, "the clipped clear starts at the cursor");
    r.check_equal_u(r.display().cell(2, 9).code, 0, "the clipped clear reaches the rectangle's right edge");
    r.check_equal_u(r.display().cell(2, 3).code, 'L', "the clipped clear leaves the column left untouched");
    r.check_equal_u(r.display().cell(2, 10).code, 'R', "the clipped clear leaves the column right untouched");
    r.check_equal_u(r.display().cell(3, 6).code, 'D', "the clipped clear never leaves the rectangle's row");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the clears");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "the clears do not move the relative cursor row");
        r.check_equal_u(cursor[1], 0, "the clears do not move the relative cursor column");
    }
}

inline void viewport_read_line_is_limited_to_the_rectangle_row(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 3, 5}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 5..7, columns 7..11");
    r.check_equal(cursor_at_absolute(r, 5, 9), krcm::display::kStatusOk,
                  "CURSOR leaves three columns to the rectangle's right edge");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("abcdef\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 3,
                  "READ_LINE delivers only as many bytes as the rectangle row has left");
    r.check_text(r.read_guest(r.binding().buffer_address(), 3), "abc",
                 "the delivered line is the prefix that fits the rectangle row");
    r.check_equal_u(r.display().cell(5, 9).code, 'a', "the echo starts at the arming cell");
    r.check_equal_u(r.display().cell(5, 11).code, 'c', "the echo reaches the rectangle's right edge");
    r.check_equal_u(r.display().cell(5, 8).code, 0,
                    "the echo does not write the column left of the rectangle");
    r.check_equal_u(r.display().cell(5, 12).code, 0,
                    "the echo does not write the column right of the rectangle");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after Enter");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 1, "Enter moves to the next relative row inside the rectangle");
        r.check_equal_u(cursor[1], 0, "Enter returns to viewport-relative column zero");
    }
    // At the rectangle's rightmost cell only one byte fits.
    r.check_equal(cursor_at_absolute(r, 5, 11), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms at the last column");
    r.display().push_text("xyz\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 1,
                  "READ_LINE at the rectangle's last column delivers one byte");
    r.check_text(r.read_guest(r.binding().buffer_address(), 1), "x",
                 "the one delivered byte is the first typed byte");
    r.check_equal_u(r.display().cell(5, 12).code, 0,
                    "the one-byte line does not spill past the rectangle");
}

inline void viewport_read_line_at_the_bottom_row_scrolls_the_rectangle(Runner& r) {
    mark_cell(r, 1, 4, 'T');
    mark_cell(r, 2, 2, 'L');
    mark_cell(r, 2, 7, 'R');
    mark_cell(r, 4, 4, 'B');
    r.check_equal(r.viewport_command(Command::SetViewport, {2, 3, 2, 4}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 2..3, columns 3..6");
    r.check_equal(cursor_at_absolute(r, 3, 4), krcm::display::kStatusOk,
                  "CURSOR places the cursor on the rectangle's bottom row");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("xy\n");
    r.check_equal_u(r.display().pending_line_length(), 2, "Enter completes the two-byte line");
    r.check_equal_u(r.display().cell(2, 4).code, 'x',
                    "Enter at the bottom row scrolls the echo into the row above");
    r.check_equal_u(r.display().cell(2, 5).code, 'y', "the whole echo moved up");
    r.check_equal_u(r.display().cell(2, 3).code, 0, "the scrolled row starts at the rectangle's left edge");
    r.check_equal_u(r.display().cell(3, 4).code, 0, "the rectangle's old bottom row is blank");
    r.check_equal_u(r.display().cell(1, 4).code, 'T', "the editor scroll left the row above untouched");
    r.check_equal_u(r.display().cell(2, 2).code, 'L',
                    "the editor scroll left the column left of the rectangle untouched");
    r.check_equal_u(r.display().cell(2, 7).code, 'R',
                    "the editor scroll left the column right of the rectangle untouched");
    r.check_equal_u(r.display().cell(4, 4).code, 'B', "the editor scroll left the row below untouched");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after Enter");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 1, "the completed line leaves the relative cursor on the bottom row");
        r.check_equal_u(cursor[1], 0, "the completed line returns the relative cursor to column zero");
    }
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 2,
                  "the completed line is delivered");
    r.check_text(r.read_guest(r.binding().buffer_address(), 2), "xy",
                 "the delivered line holds the typed bytes");
}

inline void viewport_prefill_is_limited_to_the_rectangle_row(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 3, 5}),
                  krcm::display::kStatusOk, "SET_VIEWPORT narrows to rows 5..7, columns 7..11");
    // At column 8 the rectangle row has four columns left (8..11).
    r.check_equal(cursor_at_absolute(r, 5, 8), krcm::display::kStatusOk, "CURSOR moves");
    r.check(r.binding().write_guest(r.binding().string_address(), "abcde\0", 6),
            "the wider prefill is writable guest memory");
    r.check_equal(r.call(Command::ReadLinePrefill,
                         {r.binding().buffer_address(), 16, r.binding().string_address()}),
                  krcm::display::kStatusBadArgument,
                  "a prefill wider than the columns left in the rectangle row is bad-argument");
    r.check(!r.display().editor_active(), "a rejected prefill does not arm the editor");
    r.check(r.binding().write_guest(r.binding().string_address(), "ab\0", 3),
            "the fitting prefill is writable guest memory");
    r.check_equal(r.call(Command::ReadLinePrefill,
                         {r.binding().buffer_address(), 16, r.binding().string_address()}),
                  krcm::display::kStatusNotReady, "a prefill that fits the rectangle row arms");
    r.check(r.display().editor_active(), "the fitting prefill arms the editor");
    r.check_equal_u(r.display().cell(5, 8).code, 'a', "the prefill echoes at the cursor");
    r.check_equal_u(r.display().cell(5, 9).code, 'b', "the second prefill byte echoes after it");
    r.display().push_text("c\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 3,
                  "the edited prefill is delivered within the rectangle row");
    r.check_text(r.read_guest(r.binding().buffer_address(), 3), "abc",
                 "the delivered line is the prefill plus the edit");
    r.check_equal_u(r.display().cell(5, 12).code, 0,
                    "the delivered line does not spill past the rectangle");
}

inline void viewport_leaves_keys_and_clicks_unchanged(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.display().push_key('A');
    r.display().push_key(krcm::display::kKeyLeft);
    r.display().push_click(3, 4, krcm::display::kButtonLeft);        // outside the rectangle
    r.display().push_click(7, 9, krcm::display::kButtonRight);       // inside the rectangle
    r.display().push_click(200, 300, krcm::display::kButtonMiddle);  // outside the grid
    r.check_equal(r.call(Command::GetKey), 'A', "GET_KEY returns the oldest queued key");
    r.check_equal(r.call(Command::GetKey), krcm::display::kKeyLeft,
                  "GET_KEY returns the extended key");
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusNotReady,
                  "the key queue is empty");
    std::vector<std::uint32_t> click;
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the first click is delivered");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 3, "a click outside the rectangle keeps its absolute row");
        r.check_equal_u(click[1], 4, "a click outside the rectangle keeps its absolute column");
        r.check_equal_u(click[2], krcm::display::kButtonLeft,
                        "the first click keeps its buttons");
    }
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the second click is delivered");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 7, "a click inside the rectangle keeps its absolute row");
        r.check_equal_u(click[1], 9, "a click inside the rectangle keeps its absolute column");
        r.check_equal_u(click[2], krcm::display::kButtonRight,
                        "the second click keeps its buttons");
    }
    r.check_equal(r.call_out(Command::GetClick, {}, click), krcm::display::kStatusOk,
                  "the out-of-grid click is delivered");
    if (click.size() == 3) {
        r.check_equal_u(click[0], 200, "an out-of-grid click keeps its queued row");
        r.check_equal_u(click[1], 300, "an out-of-grid click keeps its queued column");
        r.check_equal_u(click[2], krcm::display::kButtonMiddle,
                        "the out-of-grid click keeps its buttons");
    }
    r.display().close_input();
    r.check_equal(r.call(Command::GetKey), krcm::display::kStatusEndOfInput,
                  "GET_KEY still reports end-of-input under a rectangle");
    r.check_equal(r.call(Command::GetClick), krcm::display::kStatusNotReady,
                  "GET_CLICK still reports not-ready after the close");
    expect_viewport(r, {5, 7, 10, 20}, "the rectangle is unchanged by keys and clicks");
}

inline void viewport_set_grid_makes_a_full_viewport_follow_the_grid(Runner& r) {
    r.check_equal(r.call(Command::SetGrid, {20, 40, 0}), krcm::display::kStatusOk,
                  "SET_GRID resizes the full grid");
    expect_viewport(r, {0, 0, 20, 40}, "a full viewport follows the new grid");
    std::vector<std::uint32_t> info;
    r.check_equal(r.call_out(Command::Info, {}, info), krcm::display::kStatusOk, "INFO answers");
    if (info.size() == 4) {
        r.check_equal_u(info[1], 20, "INFO reports the resized rows");
        r.check_equal_u(info[2], 40, "INFO reports the resized columns");
    }
}

inline void viewport_custom_rectangle_intersects_a_grid_resize(Runner& r) {
    r.check_equal(r.call(Command::SetGrid, {20, 40, 0}), krcm::display::kStatusOk,
                  "SET_GRID starts from a full 20x40 grid");
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT selects rows 5..14, columns 7..26");
    r.check_equal(cursor_at_absolute(r, 14, 26), krcm::display::kStatusOk,
                  "CURSOR moves to the rectangle's bottom-right cell");
    // New grid 12x18: rows 5..14 intersect rows 0..11 as 5..11 (7 rows); columns 7..26
    // intersect columns 0..17 as 7..17 (11 columns).
    r.check_equal(r.call(Command::SetGrid, {12, 18, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks the grid under the rectangle");
    expect_viewport(r, {5, 7, 7, 11}, "the custom rectangle intersects the smaller grid");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the intersected resize");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 6, "the relative row clamps to the intersected rectangle's last row");
        r.check_equal_u(cursor[1], 10, "the relative column clamps to the intersected rectangle's last column");
    }
    // New grid 4x10: the rectangle's origin (row 5) is outside the new rows, so the full
    // new grid replaces it.
    r.check_equal(r.call(Command::SetGrid, {4, 10, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks the grid above the rectangle's origin");
    expect_viewport(r, {0, 0, 4, 10}, "a rectangle whose origin leaves the grid becomes full");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after the full replacement");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 3, "the relative row clamps to the new full grid's last row");
        r.check_equal_u(cursor[1], 9, "the relative column clamps to the new full grid's last column");
    }
    // New grid 4x5: a rectangle starting at column 6 is outside the new columns, so it
    // becomes full as well.
    r.check_equal(r.viewport_command(Command::SetViewport, {0, 6, 2, 4}),
                  krcm::display::kStatusOk, "SET_VIEWPORT selects rows 0..1, columns 6..9");
    r.check_equal(r.call(Command::SetGrid, {4, 5, 0}), krcm::display::kStatusOk,
                  "SET_GRID shrinks the grid left of the rectangle's origin");
    expect_viewport(r, {0, 0, 4, 5}, "a rectangle whose origin leaves the columns becomes full");
}

inline void viewport_reset_viewport_restores_full_and_cancels_the_editor(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms in the rectangle");
    r.display().push_text("ab");
    r.check(r.display().editor_active(), "the editor is active before RESET_VIEWPORT");
    r.check_equal(r.viewport_command(Command::ResetViewport), krcm::display::kStatusOk,
                  "RESET_VIEWPORT applies");
    r.check(!r.display().editor_active(), "RESET_VIEWPORT cancels the active editor");
    r.check(!r.display().line_ready(), "the cancelled editor leaves no line");
    r.check_equal_u(r.display().cell(5, 7).code, 0, "RESET_VIEWPORT erases the editor echo");
    r.check_equal_u(r.display().cell(5, 8).code, 0, "RESET_VIEWPORT erases the whole echo");
    expect_viewport(r, {0, 0, krcm::display::kDefaultRows, krcm::display::kDefaultCols},
                    "after RESET_VIEWPORT from a rectangle");
    // With the viewport already full, RESET_VIEWPORT is a no-op: an active editor survives.
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms on the full grid");
    r.display().push_text("q");
    r.check_equal(r.viewport_command(Command::ResetViewport), krcm::display::kStatusOk,
                  "RESET_VIEWPORT on a full viewport applies");
    r.check(r.display().editor_active(), "RESET_VIEWPORT on a full viewport is a no-op for the editor");
    r.display().push_text("\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 1,
                  "the editor survives the no-op RESET_VIEWPORT");
    r.check_text(r.read_guest(r.binding().buffer_address(), 1), "q",
                 "the delivered line holds the typed byte");
}

inline void viewport_reset_returns_to_the_full_viewport(Runner& r) {
    r.check_equal(r.viewport_command(Command::SetViewport, {5, 7, 10, 20}),
                  krcm::display::kStatusOk, "SET_VIEWPORT applies");
    r.check_equal(r.call(Command::Cursor, {6, 8, 1}), krcm::display::kStatusOk, "CURSOR moves");
    r.display().reset();
    expect_viewport(r, {0, 0, krcm::display::kDefaultRows, krcm::display::kDefaultCols},
                    "reset restores the full viewport");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers after reset");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "reset homes the cursor row");
        r.check_equal_u(cursor[1], 0, "reset homes the cursor column");
        r.check_equal_u(cursor[2], 1, "reset shows the cursor");
    }
}

inline void viewport_block_marshals_fields_above_a_byte(Runner& r) {
    // A grid large enough that viewport and cursor fields carry bytes above the low byte.
    r.check_equal(r.call(Command::SetGrid, {300, 300, 0}), krcm::display::kStatusOk,
                  "SET_GRID grows the grid to 300x300");
    expect_viewport(r, {0, 0, 300, 300}, "the full viewport follows the 300x300 grid");
    // row 256 (0x0100) and cols 280 (0x0118) need the high byte of a 16-bit viewport word.
    r.check_equal(r.viewport_command(Command::SetViewport, {256, 20, 44, 280}),
                  krcm::display::kStatusOk, "SET_VIEWPORT carries 16-bit fields above 255");
    expect_viewport(r, {256, 20, 44, 280}, "GET_VIEWPORT returns the 16-bit fields whole");
    r.check_equal(cursor_at_absolute(r, 256, 20), krcm::display::kStatusOk,
                  "CURSOR accepts the rectangle's top-left at row 256");
    std::vector<std::uint32_t> cursor;
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers at row 256");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 0, "GET_CURSOR returns the relative top row");
        r.check_equal_u(cursor[1], 0, "GET_CURSOR returns the relative left column");
        r.check_equal_u(cursor[2], 1, "GET_CURSOR returns visibility");
    }
    r.check_equal(cursor_at_absolute(r, 299, 299), krcm::display::kStatusOk,
                  "CURSOR accepts the rectangle's bottom-right cell");
    r.check_equal(r.call_out(Command::GetCursor, {}, cursor), krcm::display::kStatusOk,
                  "GET_CURSOR answers at row 299");
    if (cursor.size() == 3) {
        r.check_equal_u(cursor[0], 43, "GET_CURSOR returns the relative bottom row above a byte");
        r.check_equal_u(cursor[1], 279, "GET_CURSOR returns the relative bottom column above a byte");
    }
    // The rectangle still bounds output at the high coordinates: a write just inside it
    // lands on the absolute cell and the cell just outside stays blank.
    r.check_equal(cursor_at_absolute(r, 257, 21), krcm::display::kStatusOk, "CURSOR moves");
    r.check_equal(r.call(Command::PutChar, {'A'}), krcm::display::kStatusOk,
                  "PUT_CHAR writes inside the high-coordinate rectangle");
    r.check_equal_u(r.display().cell(257, 21).code, 'A',
                    "the byte lands on the absolute high-coordinate cell");
    r.check_equal_u(r.display().cell(255, 21).code, 0,
                    "a cell outside the high-coordinate rectangle stays untouched");
}

inline void range_color_background_recolors_only_the_rectangle(Runner& r) {
    r.check_equal(r.call(Command::Cursor, {2, 3, 1}), krcm::display::kStatusOk,
                  "CURSOR moves into the range");
    r.check_equal(r.call(Command::PutChar, {'A'}), krcm::display::kStatusOk,
                  "PUT_CHAR writes a code inside the range");
    r.check_equal(r.call(Command::Cursor, {0, 0, 1}), krcm::display::kStatusOk,
                  "CURSOR returns home");
    const auto inside_before = r.display().cell(2, 3);
    const auto blank_before = r.display().cell(3, 4);
    const auto outside_before = r.display().cell(1, 3);
    const std::uint32_t fg = r.display().foreground();
    const std::uint32_t bg = r.display().background();
    const std::uint16_t cursor_row = r.display().cursor_row();
    const std::uint16_t cursor_col = r.display().cursor_col();
    const std::uint32_t color = 0xA1B2C3D4u;  // the high byte survives verbatim
    r.check_equal(r.call(Command::ChangeColorBg, {2, 3, 2, 4, color}),
                  krcm::display::kStatusOk, "CHANGE_COLOR_BG recolours a rectangle");
    for (std::uint16_t row = 2; row < 4; ++row) {
        for (std::uint16_t col = 3; col < 7; ++col) {
            r.check_equal_u(r.display().cell(row, col).background, color,
                            "a cell inside the background range changes");
        }
    }
    const auto inside_after = r.display().cell(2, 3);
    r.check_equal_u(inside_after.code, inside_before.code, "the cell code survives a background range");
    r.check_equal_u(inside_after.foreground, inside_before.foreground,
                    "the foreground survives a background range");
    r.check_equal_u(r.display().cell(3, 4).code, 0, "a blank cell inside the range stays blank");
    r.check_equal_u(r.display().cell(3, 4).foreground, blank_before.foreground,
                    "a blank cell inside the range keeps its foreground");
    r.check_equal_u(r.display().cell(1, 3).background, outside_before.background,
                    "a cell above the range keeps its background");
    r.check_equal_u(r.display().cell(2, 2).background, outside_before.background,
                    "a cell left of the range keeps its background");
    r.check_equal_u(r.display().cell(4, 3).background, outside_before.background,
                    "a cell below the range keeps its background");
    r.check_equal_u(r.display().cell(2, 7).background, outside_before.background,
                    "a cell right of the range keeps its background");
    r.check_equal_u(r.display().foreground(), fg, "the current foreground is unchanged");
    r.check_equal_u(r.display().background(), bg, "the current background is unchanged");
    r.check_equal(r.display().cursor_row(), cursor_row, "the cursor row is unchanged");
    r.check_equal(r.display().cursor_col(), cursor_col, "the cursor column is unchanged");
}

inline void range_color_foreground_recolors_only_the_rectangle(Runner& r) {
    r.check_equal(r.call(Command::Cursor, {4, 5, 1}), krcm::display::kStatusOk,
                  "CURSOR moves into the range");
    r.check_equal(r.call(Command::PutChar, {'B'}), krcm::display::kStatusOk,
                  "PUT_CHAR writes a code inside the range");
    const auto inside_before = r.display().cell(4, 5);
    const auto outside_before = r.display().cell(3, 5);
    const std::uint32_t color = 0x55667788u;
    r.check_equal(r.call(Command::ChangeColorFg, {4, 5, 1, 3, color}),
                  krcm::display::kStatusOk, "CHANGE_COLOR_FG recolours a rectangle");
    for (std::uint16_t col = 5; col < 8; ++col) {
        r.check_equal_u(r.display().cell(4, col).foreground, color,
                        "a cell inside the foreground range changes");
    }
    const auto inside_after = r.display().cell(4, 5);
    r.check_equal_u(inside_after.code, inside_before.code, "the cell code survives a foreground range");
    r.check_equal_u(inside_after.background, inside_before.background,
                    "the background survives a foreground range");
    r.check_equal_u(r.display().cell(3, 5).foreground, outside_before.foreground,
                    "a cell above the foreground range is untouched");
    r.check_equal_u(r.display().cell(4, 4).foreground, outside_before.foreground,
                    "a cell left of the foreground range is untouched");
    r.check_equal_u(r.display().cell(4, 8).foreground, outside_before.foreground,
                    "a cell right of the foreground range is untouched");
}

inline void range_color_is_absolute_and_ignores_the_viewport(Runner& r) {
    r.check_equal(r.call(Command::SetViewport, {5, 7, 10, 20}), krcm::display::kStatusOk,
                  "SET_VIEWPORT narrows to rows 5..14 and columns 7..26");
    // Absolute rows 4..6, columns 6..9: it overlaps the viewport and reaches outside it.
    r.check_equal(cursor_at_absolute(r, 6, 9), krcm::display::kStatusOk,
                  "CURSOR moves to an absolute range cell inside the viewport");
    r.check_equal(r.call(Command::PutChar, {'Q'}), krcm::display::kStatusOk,
                  "PUT_CHAR writes a code in the absolute range");
    const std::uint32_t color = 0x11223344u;
    r.check_equal(r.call(Command::ChangeColorBg, {4, 6, 3, 4, color}),
                  krcm::display::kStatusOk, "CHANGE_COLOR_BG takes an absolute grid rectangle");
    for (std::uint16_t row = 4; row < 7; ++row) {
        for (std::uint16_t col = 6; col < 10; ++col) {
            r.check_equal_u(r.display().cell(row, col).background, color,
                            "the absolute range covers its grid cells");
        }
    }
    r.check_equal_u(r.display().cell(6, 9).code, 'Q', "the code inside the range survives");
    r.check_equal_u(r.display().cell(0, 0).background, 0xFF000000u,
                    "a cell outside the range and viewport is untouched");
    r.check_equal_u(r.display().cell(7, 7).background, 0xFF000000u,
                    "a cell inside the viewport but outside the range is untouched");
    r.check_equal_u(r.display().cell(4, 5).background, 0xFF000000u,
                    "a cell left of the range keeps the default background");
    r.check_equal_u(r.display().cell(4, 10).background, 0xFF000000u,
                    "a cell right of the range keeps the default background");
    r.check_equal_u(r.display().cell(7, 6).background, 0xFF000000u,
                    "a cell below the range keeps the default background");
    r.check_equal(r.display().viewport().row, 5, "the range does not change the viewport row");
    r.check_equal(r.display().viewport().col, 7, "the range does not change the viewport column");
    r.check_equal(r.display().viewport().rows, 10, "the range does not change the viewport rows");
    r.check_equal(r.display().viewport().cols, 20, "the range does not change the viewport cols");

    // Clipping is to the full 30x80 grid only: absolute rows 28..31, columns 78..81 clip
    // to rows 28..29 and columns 78..79.
    const std::uint32_t clip_color = 0x55667788u;
    r.check_equal(r.call(Command::ChangeColorBg, {28, 78, 4, 4, clip_color}),
                  krcm::display::kStatusOk, "a partly outside-grid range succeeds");
    r.check_equal_u(r.display().cell(28, 78).background, clip_color,
                    "the top-left cell of the clipped grid range changes");
    r.check_equal_u(r.display().cell(29, 79).background, clip_color,
                    "the clipped bottom-right cell changes");
    r.check_equal_u(r.display().cell(27, 78).background, 0xFF000000u,
                    "the range does not reach above its absolute row");
    r.check_equal_u(r.display().cell(28, 77).background, 0xFF000000u,
                    "the range does not reach left of its absolute column");

    // Wholly outside the grid, and zero rows or columns, are success no-ops.
    r.check_equal(r.call(Command::ChangeColorBg, {100, 100, 2, 2, 0x00000001u}),
                  krcm::display::kStatusOk, "a range wholly outside the grid succeeds");
    r.check_equal_u(r.display().cell(29, 79).background, clip_color,
                    "the outside-grid range changes no cell");
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 0, 4, 0x00000003u}),
                  krcm::display::kStatusOk, "zero rows is a no-op success");
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 4, 0, 0x00000003u}),
                  krcm::display::kStatusOk, "zero columns is a no-op success");
    r.check_equal_u(r.display().cell(0, 0).background, 0xFF000000u,
                    "a zero extent changes no cell");

    // 0xFFFF is a legal 16-bit extent: the range covers the whole grid, viewport or not.
    const std::uint32_t fill = 0x99AABBCCu;
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 0xFFFF, 0xFFFF, fill}),
                  krcm::display::kStatusOk, "a range larger than the grid clips and succeeds");
    r.check_equal_u(r.display().cell(0, 0).background, fill,
                    "the clipped range fills the grid top-left outside the viewport");
    r.check_equal_u(r.display().cell(29, 79).background, fill,
                    "the clipped range fills the grid bottom-right outside the viewport");
    r.check_equal_u(r.display().cell(14, 26).background, fill,
                    "the clipped range fills a viewport cell");
}

inline void range_color_leaves_the_editor_cursor_and_queues_alone(Runner& r) {
    r.display().push_key('k');
    r.display().push_click(1, 2, krcm::display::kButtonLeft);
    r.check_equal(r.arm_line(16), krcm::display::kStatusNotReady, "READ_LINE arms");
    r.display().push_text("ab");
    const std::uint16_t cursor_row = r.display().cursor_row();
    const std::uint16_t cursor_col = r.display().cursor_col();
    const std::uint32_t fg = r.display().foreground();
    const std::uint32_t bg = r.display().background();
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 30, 80, 0x11223344u}),
                  krcm::display::kStatusOk, "a background range applies while the editor is active");
    r.check_equal(r.call(Command::ChangeColorFg, {0, 0, 30, 80, 0x55667788u}),
                  krcm::display::kStatusOk, "a foreground range applies while the editor is active");
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 0, 80, 0x99AABBCCu}),
                  krcm::display::kStatusOk, "a zero-rows range is a success no-op");
    r.check(r.display().editor_active(), "the active line editor survives range colours");
    r.check_equal_u(r.display().cell(0, 0).code, 'a', "the echo keeps its first code");
    r.check_equal_u(r.display().cell(0, 1).code, 'b', "the echo keeps its second code");
    r.check_equal_u(r.display().cell(0, 0).background, 0x11223344u,
                    "the echo cell takes the background");
    r.check_equal_u(r.display().cell(0, 0).foreground, 0x55667788u,
                    "the echo cell takes the foreground");
    r.check_equal(r.display().cursor_row(), cursor_row, "the cursor row is unchanged");
    r.check_equal(r.display().cursor_col(), cursor_col, "the cursor column is unchanged");
    r.check_equal_u(r.display().foreground(), fg, "the current foreground is unchanged");
    r.check_equal_u(r.display().background(), bg, "the current background is unchanged");
    r.check_equal(r.call(Command::GetKey), 'k', "the queued key is untouched");
    std::vector<std::uint32_t> click_out;
    r.check_equal(r.call_out(Command::GetClick, {}, click_out), krcm::display::kStatusOk,
                  "the queued click is untouched");
    if (click_out.size() == 3) {
        r.check_equal_u(click_out[0], 1, "the click row is unchanged");
        r.check_equal_u(click_out[1], 2, "the click column is unchanged");
        r.check_equal_u(click_out[2], krcm::display::kButtonLeft, "the click buttons are unchanged");
    }
    r.display().push_text("\n");
    r.check_equal(r.call(Command::ReadLine, {r.binding().buffer_address(), 16}), 2,
                  "the editor still completes its line");
    r.check_text(r.read_guest(r.binding().buffer_address(), 2), "ab",
                 "the completed line is unchanged");
}

inline void range_color_block_carries_16bit_fields_above_a_byte(Runner& r) {
    r.check_equal(r.call(Command::SetGrid, {300, 300, 0}), krcm::display::kStatusOk,
                  "SET_GRID grows the grid to 300x300");
    const std::uint32_t outside_bg = r.display().cell(255, 270).background;
    const std::uint32_t bg = 0x89ABCDEFu;
    r.check_equal(r.call(Command::ChangeColorBg, {256, 270, 2, 2, bg}),
                  krcm::display::kStatusOk, "CHANGE_COLOR_BG carries 16-bit fields above 255");
    r.check_equal_u(r.display().cell(256, 270).background, bg,
                    "the top-left high-coordinate cell changes");
    r.check_equal_u(r.display().cell(257, 271).background, bg,
                    "the bottom-right high-coordinate cell changes");
    r.check_equal_u(r.display().cell(255, 270).background, outside_bg,
                    "the cell above the high-coordinate range is untouched");
    r.check_equal_u(r.display().cell(256, 269).background, outside_bg,
                    "the cell left of the high-coordinate range is untouched");
    const std::uint32_t fg = 0x76543210u;
    r.check_equal(r.call(Command::ChangeColorFg, {256, 270, 2, 2, fg}),
                  krcm::display::kStatusOk, "CHANGE_COLOR_FG carries 16-bit fields above 255");
    r.check_equal_u(r.display().cell(256, 270).foreground, fg,
                    "the high-coordinate foreground changes");
    r.check_equal_u(r.display().cell(257, 271).foreground, fg,
                    "the bottom-right high-coordinate foreground changes");
    r.check_equal_u(r.display().cell(256, 270).background, bg,
                    "the foreground range keeps the background");
    r.check_equal_u(r.display().cell(256, 270).code, 0,
                    "the foreground range keeps the blank code");
}

inline void range_color_rejects_fields_above_a_word(Runner& r) {
    if (!r.binding().wide_block()) return;
    const auto before = r.display().cell(0, 0);
    const std::uint32_t color = 0x00112233u;
    for (std::size_t field = 0; field < 4; ++field) {
        std::vector<std::uint32_t> fields = {0, 0, 1, 1, color};
        fields[field] = 0x10000u;
        r.check_equal(r.call(Command::ChangeColorBg, fields),
                      krcm::display::kStatusBadArgument,
                      "CHANGE_COLOR_BG rejects a field above 0xFFFF");
        r.check_equal(r.call(Command::ChangeColorFg, fields),
                      krcm::display::kStatusBadArgument,
                      "CHANGE_COLOR_FG rejects a field above 0xFFFF");
    }
    r.check_equal_u(r.display().cell(0, 0).background, before.background,
                    "a rejected range leaves the background alone");
    r.check_equal_u(r.display().cell(0, 0).foreground, before.foreground,
                    "a rejected range leaves the foreground alone");
    // 0xFFFF itself is a legal 16-bit field and clips to the grid.
    r.check_equal(r.call(Command::ChangeColorBg, {0, 0, 0xFFFF, 0xFFFF, color}),
                  krcm::display::kStatusOk, "0xFFFF is a legal 16-bit field");
    r.check_equal_u(r.display().cell(0, 0).background, color,
                    "the clipped 0xFFFF range recolours the visible grid");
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
        {"keys: out-of-range codes are not queued", cases::out_of_range_keys_are_not_queued},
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
        {"viewport: defaults to the full grid", cases::viewport_defaults_to_the_full_grid},
        {"viewport: SET_VIEWPORT round-trips absolute cells",
         cases::viewport_set_round_trips_absolute_cells},
        {"viewport: invalid SET_VIEWPORT leaves the rectangle unchanged",
         cases::viewport_invalid_set_leaves_the_rectangle_unchanged},
        {"viewport: an identical SET_VIEWPORT keeps the editor",
         cases::viewport_identical_set_keeps_the_editor},
        {"viewport: a changed SET_VIEWPORT cancels the editor and preserves the relative cursor",
         cases::viewport_changed_set_cancels_the_editor_and_preserves_the_relative_cursor},
        {"viewport: CURSOR is checked and GET_CURSOR is relative",
         cases::viewport_cursor_is_checked_and_reported_relative},
        {"viewport: CLEAR blanks only the rectangle", cases::viewport_clear_blanks_only_the_rectangle},
        {"viewport: PUT_STRING wraps at the rectangle edge",
         cases::viewport_put_wraps_at_the_rectangle_edge},
        {"viewport: scrolling stays inside the rectangle",
         cases::viewport_scroll_stays_inside_the_rectangle},
        {"viewport: controls are relative to the rectangle",
         cases::viewport_controls_are_relative_to_the_rectangle},
        {"viewport: CLEAR_CELLS and CLEAR_TO_EOL clip at the rectangle edge",
         cases::viewport_clear_cells_and_to_eol_clip_at_the_rectangle_edge},
        {"viewport: READ_LINE is limited to the rectangle row",
         cases::viewport_read_line_is_limited_to_the_rectangle_row},
        {"viewport: READ_LINE at the bottom row scrolls the rectangle",
         cases::viewport_read_line_at_the_bottom_row_scrolls_the_rectangle},
        {"viewport: prefill is limited to the rectangle row",
         cases::viewport_prefill_is_limited_to_the_rectangle_row},
        {"viewport: keys and clicks ignore the rectangle",
         cases::viewport_leaves_keys_and_clicks_unchanged},
        {"viewport: a full viewport follows a grid resize",
         cases::viewport_set_grid_makes_a_full_viewport_follow_the_grid},
        {"viewport: a custom rectangle intersects a grid resize",
         cases::viewport_custom_rectangle_intersects_a_grid_resize},
        {"viewport: RESET_VIEWPORT restores full and cancels the editor",
         cases::viewport_reset_viewport_restores_full_and_cancels_the_editor},
        {"viewport: reset returns to the full viewport",
         cases::viewport_reset_returns_to_the_full_viewport},
        {"viewport: the block carries fields above a byte",
         cases::viewport_block_marshals_fields_above_a_byte},
        {"range colour: background recolours only the range",
         cases::range_color_background_recolors_only_the_rectangle},
        {"range colour: foreground recolours only the range",
         cases::range_color_foreground_recolors_only_the_rectangle},
        {"range colour: absolute, ignores the viewport and clips to the grid",
         cases::range_color_is_absolute_and_ignores_the_viewport},
        {"range colour: leaves editor, cursor and queues alone",
         cases::range_color_leaves_the_editor_cursor_and_queues_alone},
        {"range colour: block carries 16-bit fields above a byte",
         cases::range_color_block_carries_16bit_fields_above_a_byte},
        {"range colour: fields above 0xFFFF are bad argument",
         cases::range_color_rejects_fields_above_a_word},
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
