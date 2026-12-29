#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "io_log.h"

namespace krdbg {

// The target descriptor is the adapter's answer to "what state does this
// machine have?". The surface renders every group generically; it never knows a
// register number or an instruction width. See PLAN.md §4.3.
enum class RegisterRole { General, Pc, Sp, Fp, Flags, Control, Other };
enum class ValueFormat { Hex, Unsigned, Signed, Float32, Float64, Char, Bool };
enum class GroupKind { Registers, Flags, Matrix, Values };

struct RegisterDef {
    std::string id;        // stable key: "r0", "pc", "f0", "cr3"
    std::string label;     // display: "R0", "PC", "F0", "CR3"
    unsigned bits = 32;    // 8, 16, 32, 64, 128
    ValueFormat format = ValueFormat::Hex;
    RegisterRole role = RegisterRole::General;
    bool writable = true;
};

struct FlagDef {
    std::string id;        // "z", "n", "c", "v", "i", "k"
    std::string label;     // "Z"
    std::string description;
    unsigned bit = 0;
    bool writable = true;
};

struct RegisterGroup {
    std::string id;        // "gpr", "fpr", "flags", "tiles", "control"
    std::string title;     // panel heading
    GroupKind kind = GroupKind::Registers;
    int columns = 2;       // layout hint
    std::vector<RegisterDef> registers;
    int matrix_rows = 0;   // kind == Matrix
    int matrix_columns = 0;
};

struct MemoryRegion {
    std::string name;
    std::uint64_t base = 0;
    std::uint64_t size = 0;
    bool readable = true;
    bool writable = false;
    bool executable = false;
};

struct TargetLayout {
    std::string name;                 // "KR32", "KR16"
    unsigned address_bits = 32;
    unsigned pointer_bits = 32;
    unsigned instruction_alignment = 4;
    // When true, a disassembly row advances by InstructionView::length instead
    // of a fixed alignment (variable-length encodings such as kr216).
    bool variable_instruction_length = false;
    bool little_endian = true;
    std::string step_unit = "instructions";
    std::vector<RegisterGroup> groups;
    std::vector<FlagDef> flags;
    std::vector<MemoryRegion> memory;
    bool has_framebuffer = false;
    bool has_com_port = false;
    bool has_text_display = false;
};

// What a span of the guest address space is for. The role is a display and
// summary classification, not a protection: `MemoryRegion` already carries the
// read/write/execute facts.
enum class MemoryRole { Code, Data, Stack, Heap, Other };

// One span of the memory-usage summary the debugger shows in the State panel
// and dumps headlessly. `reserved` is the size the machine fixes for the span;
// `used` is how much of it the loaded program occupies, valid only when
// `used_known`. An adapter that cannot measure `used` must leave the flag false
// instead of reporting zero: unknown and empty are different states.
struct MemorySpan {
    MemoryRole role = MemoryRole::Other;
    std::string name;             // display: "code", "ram"
    std::uint64_t base = 0;
    std::uint64_t reserved = 0;   // bytes
    std::uint64_t used = 0;       // valid when used_known
    bool used_known = false;
};

// The stack span and its occupancy. `base` and `top` are the span's bounds,
// `top` being one past the highest byte; both are zero when the target cannot
// report a stack. `current` and `peak` are used bytes counted down from `top`
// (this model's stacks grow toward lower addresses). `peak_known` is false when
// the machine tracks no high-water mark, so an absent peak is not reported as
// zero. `current` is meaningful whenever known() is true.
struct StackUsage {
    std::uint64_t base = 0;
    std::uint64_t top = 0;
    std::uint64_t current = 0;    // used bytes now
    std::uint64_t peak = 0;       // valid when peak_known
    bool peak_known = false;

    [[nodiscard]] bool known() const { return top > base; }
};

enum class ContextKind { Core, Thread };

struct ContextInfo {
    std::uint32_t id = 0;
    std::uint32_t parent = 0;      // core id for a thread; 0 for a core
    ContextKind kind = ContextKind::Core;
    std::string name;              // "Core 0", "Thread 1"
    std::uint64_t pc = 0;
    bool current = false;
};

struct ScalarValue {
    std::uint64_t bits = 0;
    unsigned width = 32;
};

struct InstructionView {
    std::uint64_t address = 0;
    unsigned length = 0;               // bytes, target-specific
    std::array<std::uint8_t, 16> bytes{};
    std::string mnemonic;
    std::string operands;
    std::string comment;               // optional label/annotation
    std::string help;                  // optional tooltip
    // Structured operands a debugger can resolve against debug info without
    // parsing the rendered text.
    bool has_target = false;
    std::uint64_t target = 0;
    bool has_constant = false;
    std::uint64_t constant = 0;
    bool has_frame_offset = false;
    std::int64_t frame_offset = 0;
    // A member-field access the adapter resolved from the base register's
    // provenance and the debug payload's type table, e.g. "this->tail_" or
    // "node->value". Empty when the base, its type or the field layout is
    // unknown or ambiguous; the shared resolver emits it as the row comment.
    std::string member;
};

struct RawFrame {
    std::uint64_t pc = 0;
    std::uint64_t frame_base = 0;      // base for debug-info frame offsets
};

struct FramebufferView {
    int width = 0;
    int height = 0;
    int stride = 0;                    // bytes per row
    std::uint64_t frame_number = 0;
    std::span<const std::uint8_t> pixels;  // XRGB8888 or ARGB8888
};

// One cell of a host text terminal. The code is the display's 16-bit cell code
// (8-bit ASCII today); the colours are XRGB8888 and the high byte is not
// interpreted, so there is no alpha blending. See PLAN.md §4.11.
struct TextCell {
    std::uint16_t code = 0;
    std::uint32_t foreground = 0xFFFFFFFFu;
    std::uint32_t background = 0xFF000000u;

    bool operator==(const TextCell&) const = default;
};

struct TextCursor {
    int row = 0;
    int col = 0;
    bool visible = true;

    bool operator==(const TextCursor&) const = default;
};

// A snapshot of the whole terminal grid. `cells` is row-major, rows * cols
// entries, and stays valid until the next frame() call on the same source.
struct TextDisplayView {
    int rows = 0;
    int cols = 0;
    std::span<const TextCell> cells;
    TextCursor cursor;
};

// Guest key codes forwarded to a text display. They are neutral device values,
// not a platform key namespace: printable input travels as its code point
// through ITextDisplay::send_key(), and only the non-printable keys below are
// enumerated.
enum class TextKey : int {
    Backspace = 8,
    Tab = 9,
    Enter = 13,
    Escape = 27,
    Left = 0x0102,
    Right = 0x0103,
};

// The button bits of a cell-coordinate click. The wheel is not reported.
enum class TextButton : std::uint16_t {
    Left = 1,
    Right = 2,
    Middle = 4,
};

enum class StopKind { Retired, Halted, Fault, Budget, Interrupted, Unresolved };
// The instruction the machine was executing when it took an unhandled trap.
// `pc` is the pre-handler victim PC, not the (possibly zero) handler PC left in
// the architectural PC. `address` is present only when the machine reported a
// fault address for this trap.
struct FaultInfo {
    std::uint64_t pc = 0;
    std::string reason;
    bool has_address = false;
    std::uint64_t address = 0;
};
struct StopResult {
    StopKind kind = StopKind::Retired;
    std::string message;
    std::optional<FaultInfo> fault;

    StopResult() = default;
    StopResult(StopKind stop_kind, std::string stop_message,
               std::optional<FaultInfo> stop_fault = std::nullopt)
        : kind(stop_kind), message(std::move(stop_message)),
          fault(std::move(stop_fault)) {}
};

// A simple three-register byte port, not a UART. The VM sees OUT, IN and
// STATUS; the debugger-side interface exposes the same handshake one byte at a
// time. See PLAN.md §4.4.
struct ComPortStatus {
    bool rx_ready = false;   // RX_READY: the VM can read IN
    bool tx_ready = false;   // TX_READY: the VM can write OUT
    bool overrun = false;    // an input byte was overwritten or dropped
};

class IComPort {
public:
    virtual ~IComPort() = default;
    virtual std::string name() const { return "COM1"; }
    virtual ComPortStatus status() const = 0;
    // Consumes OUT and releases it for the VM; false when it is empty.
    virtual bool read_output(std::uint8_t& byte) = 0;
    // Fills IN; false when it already holds a byte.
    virtual bool write_input(std::uint8_t byte) = 0;
    virtual void clear_overrun() = 0;
};

// A committed framebuffer. The guest owns everything drawn into it, including
// any cell-based text console it chooses to render there.
class IVideoSource {
public:
    virtual ~IVideoSource() = default;
    virtual bool frame(FramebufferView& out) const = 0;
    virtual std::uint64_t framebuffer_base() const { return 0; }
};

// A host text terminal: the VM's character-cell display and its own input
// channel. The target owns the screen; the debugger renders the cells and
// forwards guest input. It is independent of IComPort and IVideoSource (PLAN.md
// §1.1 and §4.11).
class ITextDisplay {
public:
    virtual ~ITextDisplay() = default;
    virtual std::string name() const { return "DISPLAY"; }
    // Fills the view with the current grid and cursor. The referenced cells stay
    // valid until the next frame() call on this object. False when there is no
    // frame to show.
    virtual bool frame(TextDisplayView& out) const = 0;
    // Guest input. send_key() takes a printable code point or a TextKey value;
    // send_text() types a whole string; send_click() reports a cell coordinate
    // and a TextButton mask. Returns false when the target refuses the input.
    virtual bool send_key(int key) = 0;
    virtual bool send_text(std::string_view text) = 0;
    virtual bool send_click(int row, int col, std::uint16_t buttons) = 0;
    // Closes the terminal's input source (stdin) without affecting the click
    // or key queues. Returns false when the target has no closeable source.
    virtual bool close_input() { return false; }
    // Host-driven grid resize when the user drags a DISPLAY pop-out. A target
    // that exposes the shared display device updates its TextDisplay grid here;
    // the guest observes the new geometry through display_get_grid()/INFO.
    virtual bool resize_grid(int /*rows*/, int /*cols*/) { return false; }
    // A locked grid is owned by the guest: the debugger must not resize the
    // grid or the DISPLAY window in response to a drag.
    [[nodiscard]] virtual bool grid_locked() const { return false; }
};

// The complete VM-facing interface. The adapter implements this; krdbg never
// includes a VM header. All methods act on the selected context unless stated
// otherwise.
class IDebugTarget {
public:
    virtual ~IDebugTarget() = default;

    virtual const TargetLayout& layout(std::uint32_t context) const = 0;

    // Execution contexts: one per core or thread. Single-core targets return 1.
    virtual std::vector<ContextInfo> contexts() const = 0;
    virtual bool select_context(std::uint32_t id) = 0;
    virtual std::uint32_t current_context() const = 0;

    // Execution. `budget` is in layout().step_unit.
    virtual StopResult step_instruction() = 0;
    virtual StopResult run(std::uint64_t budget) = 0;
    virtual bool halted() const = 0;
    virtual std::uint64_t pc() const = 0;
    virtual bool set_pc(std::uint64_t pc) = 0;
    // Monotonic instruction count since the target was loaded. Aggregate
    // across all cores/threads; never reset by the debugger.
    virtual std::uint64_t instructions_executed() const = 0;
    virtual bool reset(std::string& error) = 0;

    // Optional debugger I/O observer. Adapters call it at the point a guest
    // write/read is accepted, with the raw bytes and the producing pre-retire
    // PC. The observer captures the instruction counter itself. A target with
    // no observer installed must behave exactly as before.
    using IoObserver = std::function<void(DebugIoChannel, std::string_view)>;
    virtual void set_io_observer(IoObserver /*observer*/) {}

    // State.
    virtual bool read_value(std::string_view group, int index,
                            ScalarValue& value) const = 0;
    virtual bool write_value(std::string_view group, int index,
                             ScalarValue value) = 0;
    virtual bool read_flags(std::uint64_t& bits) const = 0;
    virtual bool write_flags(std::uint64_t bits) = 0;
    virtual bool read_matrix(std::string_view group, int row, int column,
                             float& value) const = 0;
    virtual bool write_matrix(std::string_view group, int row, int column,
                              float value) = 0;

    // Memory and code.
    virtual bool read_memory(std::uint64_t address,
                             std::span<std::uint8_t> out) const = 0;
    virtual bool write_memory(std::uint64_t address,
                              std::span<const std::uint8_t> in) = 0;
    virtual bool disassemble(std::uint64_t address,
                             InstructionView& out) const = 0;
    virtual std::vector<RawFrame> unwind() const = 0;

    // Memory-usage summary for the selected context (memory-usage phase 1).
    // Optional: the default derives spans from layout().memory and the SP
    // register and invents no measurement. The writable region that holds SP is
    // the stack, an executable region is code, and every other region is data;
    // `used` is known only for the stack, where it is the occupancy above SP.
    // `stack_usage()` derives the current occupancy the same way and leaves the
    // peak unknown. An adapter that knows its image sections overrides both.
    virtual std::vector<MemorySpan> memory_usage() const {
        std::vector<MemorySpan> spans;
        const TargetLayout& target = layout(current_context());
        std::uint64_t sp = 0;
        const bool sp_known = read_stack_pointer(sp);
        for (const MemoryRegion& region : target.memory) {
            MemorySpan span;
            span.name = region.name;
            span.base = region.base;
            span.reserved = region.size;
            const bool holds_stack =
                sp_known && region.writable && region.size != 0 &&
                sp >= region.base && sp - region.base <= region.size;
            if (holds_stack) {
                span.role = MemoryRole::Stack;
                span.used = region.size - (sp - region.base);
                span.used_known = true;
            } else if (region.executable) {
                span.role = MemoryRole::Code;
            } else {
                span.role = MemoryRole::Data;
            }
            spans.push_back(std::move(span));
        }
        return spans;
    }

    virtual StackUsage stack_usage() const {
        StackUsage usage;
        const TargetLayout& target = layout(current_context());
        std::uint64_t sp = 0;
        if (!read_stack_pointer(sp)) {
            return usage;
        }
        for (const MemoryRegion& region : target.memory) {
            if (!region.writable || region.size == 0 ||
                sp < region.base || sp - region.base > region.size) {
                continue;
            }
            usage.base = region.base;
            usage.top = region.base + region.size;
            usage.current = usage.top - sp;
            return usage;
        }
        return usage;
    }

    // Optional devices. A target may expose any combination of them: a COM
    // byte port, a framebuffer, and a character-cell text terminal. The three
    // are independent, and each defaults to null so an adapter that does not
    // implement a device is unchanged.
    virtual IComPort* com_port() { return nullptr; }
    virtual const IVideoSource* video() const { return nullptr; }
    virtual ITextDisplay* text_display() { return nullptr; }

protected:
    // Reads the stack pointer for the selected context from the register the
    // layout marks with RegisterRole::Sp. The fallback memory summary and any
    // adapter that derives stack occupancy share this rule; a target without an
    // SP register reports false and therefore no stack.
    [[nodiscard]] bool read_stack_pointer(std::uint64_t& sp) const {
        const TargetLayout& target = layout(current_context());
        for (const RegisterGroup& group : target.groups) {
            for (std::size_t index = 0; index < group.registers.size(); ++index) {
                if (group.registers[index].role != RegisterRole::Sp) {
                    continue;
                }
                ScalarValue value;
                if (!read_value(group.id, static_cast<int>(index), value)) {
                    return false;
                }
                sp = value.bits;
                return true;
            }
        }
        return false;
    }
};

} // namespace krdbg
