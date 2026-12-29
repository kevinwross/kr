#include "test_framework.h"

#include "adapter_display_parity.h"
#include "build_chain.h"

#include <filesystem>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "kr232_adapter.h"
#include "krdbg/disassembly.h"
#include "krdbg/session.h"

#include <kr232/devices.h>

namespace {

std::string fixture_path() {
    return std::string(KRDBG_KR232_FIXTURE);
}

// The DISPLAY grid as text, one line per row, with NUL cells as spaces.
std::string display_text(krdbg::ITextDisplay* display) {
    if (display == nullptr) {
        return {};
    }
    krdbg::TextDisplayView view;
    if (!display->frame(view)) {
        return {};
    }
    std::string text;
    for (int row = 0; row < view.rows; ++row) {
        for (int col = 0; col < view.cols; ++col) {
            const std::uint16_t code =
                view.cells[static_cast<std::size_t>(row) *
                               static_cast<std::size_t>(view.cols) +
                           static_cast<std::size_t>(col)]
                    .code;
            if (code >= 32 && code < 127) {
                text.push_back(static_cast<char>(code));
            } else {
                text.push_back(code == 0 ? ' ' : '.');
            }
        }
        text.push_back('\n');
    }
    return text;
}

std::string serial_text(krdbg::IComPort* port) {
    std::string text;
    if (port == nullptr) {
        return text;
    }
    std::uint8_t byte = 0;
    while (port->read_output(byte)) {
        text.push_back(static_cast<char>(byte));
    }
    return text;
}

// ---- guest observation of the device window ---------------------------------
//
// The adapter exposes a loaded machine only through IDebugTarget, and the
// device window is kernel-only MMIO that read_memory does not serve. A test that
// wants the keyboard page therefore executes a guest load from it, exactly as a
// framebuffer program does: a few kernel-mode instructions are written into
// unused RAM and stepped, the way kr232_adapter_advances_by_decoded_length
// already places scratch code.
constexpr std::uint32_t kInjectedCode = 0x00100000u;
constexpr std::uint32_t kInjectedBuffer = 0x00100100u;
// kr232-devices.md §6: page 6 is the keyboard. DATA at +0x00 pops one event
// (all ones when empty); STATUS at +0x04 has AVAILABLE in bit 0 and the queue
// count in bits 8-15.
constexpr std::uint32_t kKeyboardPage = 0xFFF06000u;
constexpr std::uint32_t kKeyboardData = kKeyboardPage + 0x00u;
constexpr std::uint32_t kKeyboardStatus = kKeyboardPage + 0x04u;
constexpr std::uint32_t kNoEvent = 0xFFFFFFFFu;

void append_word(std::vector<std::uint8_t>& code, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        code.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
}

// kr232-isa §5: 0x50 | Rd is `LD Rd, #imm32`, five bytes little-endian.
void append_load_immediate(std::vector<std::uint8_t>& code, std::uint8_t reg,
                           std::uint32_t value) {
    code.push_back(static_cast<std::uint8_t>(0x50u | reg));
    append_word(code, value);
}

// kr232-isa §5: 0x60 | Rd is `LD Rd, [addr32]`, five bytes little-endian.
void append_load_absolute(std::vector<std::uint8_t>& code, std::uint8_t reg,
                          std::uint32_t address) {
    code.push_back(static_cast<std::uint8_t>(0x60u | reg));
    append_word(code, address);
}

// Writes `code` at kInjectedCode, sets PC to it, and retires `instructions`
// instructions. A non-retired step means the injected program is wrong, so it
// fails rather than silently leaving a register unset.
void run_injected(krdbg::IDebugTarget& target,
                  const std::vector<std::uint8_t>& code, int instructions) {
    CHECK(target.write_memory(kInjectedCode,
                              std::span<const std::uint8_t>(code)));
    CHECK(target.set_pc(kInjectedCode));
    for (int index = 0; index < instructions; ++index) {
        const krdbg::StopResult stop = target.step_instruction();
        CHECK(stop.kind == krdbg::StopKind::Retired);
    }
}

// Executes one guest load from the device window and returns the word read.
// R2 is the adapter's result register and remains readable afterwards.
std::uint32_t read_device_word(krdbg::IDebugTarget& target, std::uint32_t address) {
    std::vector<std::uint8_t> code;
    append_load_absolute(code, 2, address);
    run_injected(target, code, 1);
    krdbg::ScalarValue result;
    CHECK(target.read_value("gpr", 2, result));
    return static_cast<std::uint32_t>(result.bits);
}

// Runs the guest's one-byte standard-input read (SYS 2, descriptor 0) and
// returns the SYS result: 1 with `byte` filled when the display queue had a
// byte, or kRefused (-1) when it had nothing. The empty read is also what arms
// the display's line editor, which is when a key sent afterwards is echoed.
std::uint32_t read_display_byte(krdbg::IDebugTarget& target, std::uint8_t& byte) {
    std::vector<std::uint8_t> code;
    append_load_immediate(code, 7, 2);  // SYS call 2: read
    append_load_immediate(code, 2, 0);  // descriptor 0: the display's input
    append_load_immediate(code, 3, kInjectedBuffer);
    append_load_immediate(code, 4, 1);  // one byte
    code.push_back(0x73);               // SYS (kr232-isa §4.2)
    run_injected(target, code, 5);
    krdbg::ScalarValue result;
    CHECK(target.read_value("gpr", 2, result));
    if (result.bits == 1U) {
        CHECK(target.read_memory(kInjectedBuffer,
                                 std::span<std::uint8_t>(&byte, 1)));
    }
    return static_cast<std::uint32_t>(result.bits);
}

} // namespace

KRDBG_TEST(kr232_adapter_loads_container_and_layout) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error);
    CHECK(ok);
    if (!ok || loaded.target == nullptr) {
        return;
    }
    CHECK(loaded.debug_path == krdbg::kr232adapter::DebugPath::Kdbg);
    CHECK(loaded.info.has_value());
    if (loaded.info.has_value()) {
        CHECK_EQ(loaded.info->target_id, 5U);
        CHECK_EQ(loaded.info->pointer_bits, 32U);
    }

    const krdbg::TargetLayout& layout = loaded.target->layout(0);
    CHECK(layout.name == "KR232");
    CHECK_EQ(layout.address_bits, 32U);
    CHECK_EQ(layout.pointer_bits, 32U);
    CHECK(layout.variable_instruction_length);

    // R13 is the frame pointer the ENTER/LEAVE chain builds, so it carries the
    // FP label and the Fp role unwind() follows. R12 is an ordinary register
    // now that the trap-frame pointer lives in kernel memory.
    const krdbg::RegisterGroup* gpr = nullptr;
    for (const krdbg::RegisterGroup& group : layout.groups) {
        if (group.id == "gpr") {
            gpr = &group;
        }
    }
    CHECK(gpr != nullptr);
    if (gpr != nullptr) {
        // R0 and R1 are the ISA's constants, so they are displayed but not
        // editable.
        CHECK(gpr->registers.size() >= 2U);
        if (gpr->registers.size() >= 2U) {
            CHECK(!gpr->registers[0].writable);
            CHECK(!gpr->registers[1].writable);
            CHECK(gpr->registers[2].writable);
        }
        CHECK_EQ(gpr->registers[12].label, std::string("R12"));
        CHECK(gpr->registers[12].role == krdbg::RegisterRole::General);
        CHECK_EQ(gpr->registers[13].label, std::string("FP"));
        CHECK(gpr->registers[13].role == krdbg::RegisterRole::Fp);
        CHECK(gpr->registers[14].role == krdbg::RegisterRole::Pc);
        CHECK(gpr->registers[15].role == krdbg::RegisterRole::Sp);
        int frame_pointers = 0;
        for (const krdbg::RegisterDef& def : gpr->registers) {
            if (def.role == krdbg::RegisterRole::Fp) {
                ++frame_pointers;
            }
        }
        CHECK_EQ(frame_pointers, 1);
    }

    // K and I are hardware-owned, so the debugger may show them but not set them.
    bool saw_k = false;
    bool saw_i = false;
    for (const krdbg::FlagDef& flag : layout.flags) {
        if (flag.id == "k") {
            saw_k = true;
            CHECK(!flag.writable);
        }
        if (flag.id == "i") {
            saw_i = true;
            CHECK(!flag.writable);
        }
    }
    CHECK(saw_k);
    CHECK(saw_i);

    // The seven flags render from a Flags group whose entries map one to one to
    // the layout's FlagDefs, so the panel rows and the FLAGS word cannot disagree.
    const krdbg::RegisterGroup* flags_group = nullptr;
    for (const krdbg::RegisterGroup& group : layout.groups) {
        if (group.kind == krdbg::GroupKind::Flags) {
            flags_group = &group;
        }
    }
    CHECK(flags_group != nullptr);
    if (flags_group != nullptr) {
        CHECK_EQ(flags_group->id, std::string("flags"));
        CHECK_EQ(flags_group->registers.size(), 7U);
        CHECK_EQ(flags_group->registers.size(), layout.flags.size());
        for (std::size_t index = 0; index < flags_group->registers.size(); ++index) {
            const krdbg::RegisterDef& def = flags_group->registers[index];
            CHECK_EQ(def.id, layout.flags[index].id);
            CHECK_EQ(def.label, layout.flags[index].label);
            CHECK_EQ(def.bits, 1U);
            CHECK(def.format == krdbg::ValueFormat::Bool);
            CHECK(def.role == krdbg::RegisterRole::Flags);
            CHECK_EQ(def.writable, layout.flags[index].writable);
        }
    }

    // Both unbacked gaps are neither readable nor writable.
    int read_only_gaps = 0;
    for (const krdbg::MemoryRegion& region : layout.memory) {
        if (!region.readable) {
            ++read_only_gaps;
            CHECK(!region.writable);
        }
    }
    CHECK_EQ(read_only_gaps, 2);
}

KRDBG_TEST(kr232_adapter_flags_are_per_bit) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }

    // Writing Z sets only Z, and clearing it clears only Z: the index selects
    // the bit the Flags group's RegisterDef names.
    std::uint64_t before = 0;
    CHECK(loaded.target->read_flags(before));
    krdbg::ScalarValue one;
    one.bits = 1;
    one.width = 1;
    CHECK(loaded.target->write_value("flags", 0, one));
    std::uint64_t after = 0;
    CHECK(loaded.target->read_flags(after));
    CHECK_EQ(after ^ before, std::uint64_t{1} << 0);

    one.bits = 0;
    CHECK(loaded.target->write_value("flags", 0, one));
    CHECK(loaded.target->read_flags(after));
    CHECK_EQ(after, before);

    // K and I are hardware-owned. A write through either is accepted and leaves
    // the machine's value alone, exactly as a whole-word write to R11 does.
    for (const int index : {4, 6}) {
        std::uint64_t flags_before = 0;
        CHECK(loaded.target->read_flags(flags_before));
        krdbg::ScalarValue toggled;
        toggled.bits =
            ((flags_before >> static_cast<unsigned>(index)) & 1u) ^ 1u;
        toggled.width = 1;
        CHECK(loaded.target->write_value("flags", index, toggled));
        std::uint64_t flags_after = 0;
        CHECK(loaded.target->read_flags(flags_after));
        CHECK_EQ(flags_after, flags_before);
    }

    // Every flag row reads the same bit the word holds, so the panel and the
    // FLAGS word agree.
    std::uint64_t word = 0;
    CHECK(loaded.target->read_flags(word));
    for (int index = 0; index < 7; ++index) {
        krdbg::ScalarValue value;
        CHECK(loaded.target->read_value("flags", index, value));
        CHECK_EQ(value.width, 1U);
        CHECK_EQ(value.bits, (word >> static_cast<unsigned>(index)) & 1u);
    }

    // An index outside the seven flags is not a register.
    krdbg::ScalarValue value;
    CHECK(!loaded.target->read_value("flags", 7, value));
    CHECK(!loaded.target->read_value("flags", -1, value));
    CHECK(!loaded.target->write_value("flags", 7, value));
}

KRDBG_TEST(kr232_adapter_reads_registers_and_disassembles) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        return;
    }
    CHECK(loaded.target != nullptr);

    krdbg::ScalarValue value;
    CHECK(loaded.target->read_value("gpr", 15, value));
    CHECK_EQ(value.width, 32U);

    // R0/R1 are constants: the write is rejected and the value cannot change.
    krdbg::ScalarValue attempt{0xDEADBEEFU, 32};
    CHECK(!loaded.target->write_value("gpr", 0, attempt));
    CHECK(!loaded.target->write_value("gpr", 1, attempt));
    CHECK(loaded.target->read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0U);
    CHECK(loaded.target->read_value("gpr", 1, value));
    CHECK_EQ(value.bits, 1U);

    // The program halts, and every instruction the debugger steps is one byte or
    // more and advances by its own decoded length.
    const std::uint64_t pc = loaded.target->pc();
    krdbg::InstructionView view;
    CHECK(loaded.target->disassemble(pc, view));
    CHECK(view.length >= 1);
    CHECK(!view.mnemonic.empty());
}

KRDBG_TEST(kr232_adapter_steps_runs_and_keeps_k_and_i) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        return;
    }
    CHECK(loaded.target != nullptr);

    const std::uint64_t entry = loaded.target->pc();
    CHECK(entry != 0U);

    // One step retires exactly one instruction.
    const krdbg::StopResult stepped = loaded.target->step_instruction();
    CHECK(stepped.kind == krdbg::StopKind::Retired);
    CHECK(loaded.target->instructions_executed() >= 1U);

    // Running to the end halts, and the halt is reported as such.
    const krdbg::StopResult ran = loaded.target->run(1000000);
    CHECK(ran.kind == krdbg::StopKind::Halted);
    CHECK(loaded.target->halted());

    // A register write is visible to a read.
    krdbg::ScalarValue value;
    value.bits = 0x1234;
    value.width = 32;
    CHECK(loaded.target->write_value("gpr", 6, value));
    CHECK(loaded.target->read_value("gpr", 6, value));
    CHECK_EQ(value.bits, 0x1234U);

    // K and I are hardware-owned. The machine starts in kernel mode with
    // interrupts known, and a debugger write must not change either.
    std::uint64_t before = 0;
    CHECK(loaded.target->read_flags(before));
    CHECK(loaded.target->write_flags(0));
    std::uint64_t after = 0;
    CHECK(loaded.target->read_flags(after));
    CHECK_EQ(after & 0x40U, before & 0x40U);  // K unchanged
    CHECK_EQ(after & 0x10U, before & 0x10U);  // I unchanged

    // Setting the PC moves it.
    CHECK(loaded.target->set_pc(entry));
    CHECK_EQ(loaded.target->pc(), entry);
}

KRDBG_TEST(kr232_adapter_advances_by_decoded_length) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        return;
    }
    CHECK(loaded.target != nullptr);

    // Place a one-byte `ret` followed by a two-byte store in scratch kernel RAM.
    // The disassembler must advance by the decoded length, so the byte after `ret`
    // is the next instruction rather than the middle of a guess.
    const std::uint64_t scratch = 0x400;
    const std::uint8_t code[] = {0x70, 0x8F, 0x32};
    CHECK(loaded.target->write_memory(scratch, code));

    krdbg::InstructionView view;
    CHECK(loaded.target->disassemble(scratch, view));
    CHECK(view.mnemonic == "ret");
    CHECK_EQ(view.length, 1U);

    krdbg::InstructionView next;
    CHECK(loaded.target->disassemble(scratch + 1, next));
    CHECK(next.mnemonic == "st");
    CHECK_EQ(next.length, 2U);

    // The view carries the structured operands the label resolver consumes: an
    // absolute constant and a resolved control-flow target.
    const std::uint8_t labelled[] = {0x56, 0x20, 0x12, 0x00, 0x00,
                                     0xD0, 0x06, 0x00};
    CHECK(loaded.target->write_memory(scratch, labelled));
    krdbg::InstructionView load;
    CHECK(loaded.target->disassemble(scratch, load));
    CHECK(load.has_constant);
    CHECK_EQ(load.constant, 0x1220U);
    krdbg::InstructionView call;
    CHECK(loaded.target->disassemble(scratch + 5, call));
    CHECK(call.has_target);
    CHECK_EQ(call.target, scratch + 5 + 3 + 6);

    // And a walk from the entry advances by at least one byte at every step.
    std::uint64_t address = scratch;
    bool saw_long = false;
    for (int step = 0; step < 64; ++step) {
        krdbg::InstructionView step_view;
        if (!loaded.target->disassemble(address, step_view)) {
            break;
        }
        CHECK(step_view.length >= 1U);
        if (step_view.length > 1U) {
            saw_long = true;
        }
        address += step_view.length;
    }
    CHECK(saw_long);
}

KRDBG_TEST(kr232_adapter_exposes_com_and_video) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string session = std::string(KRDBG_SOURCE_ROOT) +
                                "/tests/fixtures/kr232/session.kr232";
    if (!krdbg::kr232adapter::load_image(session, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);

    // The fixture says one byte on the console, draws and flips, then exits 7.
    (void)loaded.target->run(1000000);
    CHECK(loaded.target->halted());
    // The regenerated session runs 970 instructions after the zero/one and
    // direct-branch codegen changes; 500 still proves the loops ran rather than
    // stopping at the entry.
    CHECK(loaded.target->instructions_executed() > 500U);

    const krdbg::TargetLayout& layout = loaded.target->layout(0);
    CHECK(layout.has_com_port);
    CHECK(layout.has_framebuffer);
    // The shared krcm::display terminal page is DISPLAY; the console page stays
    // the debug serial stream behind COM.
    CHECK(layout.has_text_display);
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        krdbg::TextDisplayView view;
        CHECK(display->frame(view));
        CHECK(view.rows > 0);
        CHECK(view.cols > 0);
        CHECK_EQ(view.cells.size(),
                 static_cast<std::size_t>(view.rows) *
                     static_cast<std::size_t>(view.cols));
        CHECK(view.cursor.visible);
    }
    krdbg::IComPort* com = loaded.target->com_port();
    CHECK(com != nullptr);
    // The fixture's console byte is standard output now, which the runtime routes
    // to the DISPLAY terminal page; the console page is the debug serial stream
    // and stays empty.
    if (display != nullptr) {
        CHECK(display_text(display).find('A') != std::string::npos);
    }
    CHECK_EQ(serial_text(com), std::string());

    const krdbg::IVideoSource* video = loaded.target->video();
    CHECK(video != nullptr);
    if (video != nullptr) {
        krdbg::FramebufferView view;
        CHECK(video->frame(view));
        CHECK_EQ(view.width, 800);
        CHECK_EQ(view.height, 600);
        CHECK_EQ(view.stride, 3200);
        CHECK(view.frame_number >= 1U);
        CHECK(!view.pixels.empty());
    }
}

KRDBG_TEST(kr232_com_status_tracks_the_console) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string session = std::string(KRDBG_SOURCE_ROOT) +
                                "/tests/fixtures/kr232/session.kr232";
    if (!krdbg::kr232adapter::load_image(session, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::IComPort* com = loaded.target->com_port();
    CHECK(com != nullptr);
    if (com == nullptr) {
        return;
    }

    // Nothing is queued for the guest, so RX is empty; TX is always ready
    // because the console never refuses a guest write.
    krdbg::ComPortStatus status = com->status();
    CHECK(!status.rx_ready);
    CHECK(status.tx_ready);
    CHECK(!status.overrun);

    // The guest's standard output goes to the DISPLAY terminal page, not to the
    // console page, so the debug serial stream stays empty while the display has
    // the byte. The console page has no output-side status bit (TX_READY is
    // constant), so the output evidence is the device split itself.
    const krdbg::StopResult ran = loaded.target->run(1000000);
    CHECK(ran.kind == krdbg::StopKind::Halted);
    CHECK_EQ(serial_text(com), std::string());
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        CHECK(display_text(display).find('A') != std::string::npos);
    }
    status = com->status();
    CHECK(status.tx_ready);
    CHECK(!status.rx_ready);
    CHECK(!status.overrun);

    // A debugger byte goes into the same queue the guest's IN reads, and the
    // machine's own status word reports it.
    CHECK(com->write_input(static_cast<std::uint8_t>('X')));
    status = com->status();
    CHECK(status.rx_ready);
    CHECK(status.tx_ready);

    // The queue holds kConsoleQueue bytes; an arrival that does not fit is
    // dropped and sets the sticky OVERRUN bit, which write_input itself cannot
    // report per byte and clear_overrun clears through the W1C register.
    for (std::size_t i = 1; i < kr232::Devices::kConsoleQueue; ++i) {
        CHECK(com->write_input(static_cast<std::uint8_t>('a' + i)));
    }
    CHECK(!com->write_input(static_cast<std::uint8_t>('!')));
    status = com->status();
    CHECK(status.overrun);
    CHECK(status.rx_ready);  // the bytes already queued are still readable
    com->clear_overrun();
    status = com->status();
    CHECK(!status.overrun);
    CHECK(status.rx_ready);
}

// While the VIDEO window has guest focus the surface sends printable keys
// through ITextDisplay. A framebuffer guest reads the machine's keyboard page
// rather than the terminal key queue, so the adapter mirrors the key there as
// well: one push serves both input models.
KRDBG_TEST(kr232_adapter_mirrors_printable_keys_to_the_keyboard_page) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }

    CHECK(display->send_key('q'));

    // STATUS reports one queued event (AVAILABLE plus the count in bits 8-15)
    // and DATA pops that event.
    const std::uint32_t status = read_device_word(*loaded.target, kKeyboardStatus);
    CHECK_EQ(status & 0x1u, 1u);
    CHECK_EQ((status >> 8) & 0xFFu, 1u);
    CHECK_EQ(read_device_word(*loaded.target, kKeyboardData),
             static_cast<std::uint32_t>('q'));
    // One push is one event, not a stream of the same key.
    CHECK_EQ(read_device_word(*loaded.target, kKeyboardData), kNoEvent);

    // The terminal queue received the same key: the guest's standard-input read
    // answers it as a byte.
    std::uint8_t byte = 0;
    CHECK_EQ(read_display_byte(*loaded.target, byte), 1u);
    CHECK_EQ(byte, static_cast<std::uint8_t>('q'));
}

// A key the keyboard event page cannot carry (a code at or above 256, here the
// extended TextKey::Left) is not mirrored into it, matching the adapter's
// 8-bit range check. The display still receives it: with the line editor armed
// by an empty guest read, the editor consumes Left and the reported cursor
// shows the caret it moved.
KRDBG_TEST(kr232_adapter_does_not_mirror_out_of_range_keys_to_the_keyboard_page) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }

    // Nothing is queued, so the read answers kRefused and arms the line editor.
    std::uint8_t byte = 0;
    CHECK_EQ(read_display_byte(*loaded.target, byte), kNoEvent);

    krdbg::TextDisplayView before;
    CHECK(display->frame(before));
    const int caret_col = before.cursor.col;

    // The printable key proves the page's mirror is live in this same session:
    // the editor echoes it and the page carries it.
    CHECK(display->send_key('a'));
    krdbg::TextDisplayView typed;
    CHECK(display->frame(typed));
    CHECK_EQ(typed.cursor.col, caret_col + 1);
    CHECK_EQ(read_device_word(*loaded.target, kKeyboardData),
             static_cast<std::uint32_t>('a'));

    // TextKey::Left is 0x0102, wider than the page's event word, so it is not
    // mirrored. The editor still consumes it, moving the caret back to the start
    // of the line, which is how display receipt stays observable.
    CHECK(display->send_key(static_cast<int>(krdbg::TextKey::Left)));
    krdbg::TextDisplayView moved;
    CHECK(display->frame(moved));
    CHECK_EQ(moved.cursor.col, caret_col);
    CHECK_EQ(read_device_word(*loaded.target, kKeyboardData), kNoEvent);
}

KRDBG_TEST(kr232_adapter_steps_to_a_line_breakpoint) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string session_path = std::string(KRDBG_SOURCE_ROOT) +
                                     "/tests/fixtures/kr232/session.kr232";
    if (!krdbg::kr232adapter::load_image(session_path, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.info.has_value());
    if (!loaded.info.has_value() || loaded.info->lines.empty()) {
        CHECK(false);
        return;
    }

    // Stop on the first line of main: that is what source-level stepping means.
    std::uint64_t line_address = 0;
    for (const krdbg::LineInfo& line : loaded.info->lines) {
        if (line_address == 0 || line.address < line_address) {
            line_address = line.address;
        }
    }
    CHECK(line_address != 0U);

    auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
    krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
    session.add_address_breakpoint(line_address);
    const krdbg::StopResult stopped = session.run(1000000);
    CHECK(stopped.kind == krdbg::StopKind::Retired ||
          stopped.kind == krdbg::StopKind::Halted);
    CHECK_EQ(session.pc(), line_address);
}

KRDBG_TEST(kr232_adapter_reloads_and_refuses_garbage) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string session_path = std::string(KRDBG_SOURCE_ROOT) +
                                     "/tests/fixtures/kr232/session.kr232";
    if (!krdbg::kr232adapter::load_image(session_path, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);

    // Reloading rebuilds the machine from the image, so the PC returns to the
    // entry and the halt is forgotten.
    const std::uint64_t entry = loaded.target->pc();
    (void)loaded.target->run(1000000);
    CHECK(loaded.target->halted());
    CHECK(loaded.target->reset(error));
    CHECK(!loaded.target->halted());
    CHECK_EQ(loaded.target->pc(), entry);

    // A file that is not a container is refused, with a reason.
    const std::string garbage = std::string(KRDBG_SOURCE_ROOT) +
                                "/tests/fixtures/kr232/garbage.kr232";
    {
        std::ofstream throwaway(garbage, std::ios::binary);
        throwaway << "NOTACONTAINER";
    }
    krdbg::kr232adapter::LoadedProgram rejected;
    std::string reject_error;
    CHECK(!krdbg::kr232adapter::load_image(garbage, {}, rejected, reject_error));
    CHECK(!reject_error.empty());
    std::filesystem::remove(garbage);
}
KRDBG_TEST(kr232_adapter_unwinds_two_frames) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string nested = std::string(KRDBG_SOURCE_ROOT) +
                               "/tests/fixtures/kr232/nested_frames.kr232";
    if (!krdbg::kr232adapter::load_image(nested, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.info.has_value());
    if (!loaded.info.has_value()) {
        return;
    }

    // Stop at the entry of `inner`, so the stack holds main's frame and inner's.
    std::uint64_t inner_begin = 0;
    std::uint64_t main_begin = 0;
    for (const krdbg::FunctionInfo& function : loaded.info->functions) {
        if (function.name == "inner") {
            inner_begin = function.begin;
        } else if (function.name == "main") {
            main_begin = function.begin;
        }
    }
    CHECK(inner_begin != 0U);
    CHECK(main_begin != 0U);
    if (inner_begin == 0U || main_begin == 0U) {
        return;
    }

    auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
    const krdbg::DebugInfo loaded_info = *loaded.info;
    std::unique_ptr<krdbg::IDebugTarget> owned = std::move(loaded.target);
    krdbg::IDebugTarget* raw = owned.get();
    krdbg::DebugSession session(std::move(owned), loaded.info, reload);
    session.add_address_breakpoint(inner_begin);
    (void)session.run(1000000);
    CHECK_EQ(session.pc(), inner_begin);
    // Step through ENTER and the parameter store, stopping before the body:
    // the frame exists and the local is stored. The weighted allocator shortened
    // this prologue, so a fixed six-step count would step past the frame the test
    // inspects.
    for (int step = 0; step < 2; ++step) {
        (void)raw->step_instruction();
    }

    // Two frames, the inner one first, and the caller's return address inside main.
    const std::vector<krdbg::RawFrame> frames = raw->unwind();
    CHECK(frames.size() >= 2U);
    if (frames.size() < 2U) {
        return;
    }
    CHECK(frames[0].frame_base != 0U);
    CHECK(frames[1].frame_base != 0U);
    CHECK(frames[0].frame_base != frames[1].frame_base);
    // The innermost frame is the running function, named from its own address; the
    // frames above it carry return addresses and so name their callers. A stack
    // that starts at the caller mislabels the panel and shows the caller's locals.
    CHECK_EQ(session.call_stack().front().function, std::string("inner"));
    CHECK(!session.locals(0).empty());
    // Frame zero is the running address, so it differs from every return address
    // above it, and every frame names a function rather than nothing.
    CHECK(frames[0].pc != frames[1].pc);
    for (const krdbg::FrameView& frame : session.call_stack()) {
        CHECK(!frame.function.empty());
    }

    // The local's value, read where the payload says it lives: the debugger adds
    // the variable's frame offset to the frame base it unwound. `inner(3)` was
    // called, so the slot holds 3.
    std::int64_t local_offset = 0;
    for (const krdbg::VariableInfo& variable : loaded_info.variables) {
        if (variable.location.kind == krdbg::LocationKind::FrameOffset) {
            local_offset = variable.location.frame_offset;
        }
    }
    CHECK_EQ(local_offset, -4);
    if (local_offset != 0) {
        const std::uint64_t address =
            static_cast<std::uint64_t>(static_cast<std::int64_t>(frames[0].frame_base) +
                                       local_offset);
        std::uint8_t bytes[4] = {};
        CHECK(raw->read_memory(address, bytes));
        const std::uint32_t value = static_cast<std::uint32_t>(bytes[0]) |
                                    (static_cast<std::uint32_t>(bytes[1]) << 8) |
                                    (static_cast<std::uint32_t>(bytes[2]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[3]) << 24);
        CHECK_EQ(value, 3U);
    }






}
namespace {

std::uint64_t mix(std::uint64_t hash, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) {
        hash ^= (value >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string format_hash(std::uint64_t hash) {
    char buffer[24] = {};
    std::snprintf(buffer, sizeof(buffer), "%016llX",
                  static_cast<unsigned long long>(hash));
    return buffer;
}

} // namespace

KRDBG_TEST(kr232_adapter_loaded_state_matches_the_golden) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string nested = std::string(KRDBG_SOURCE_ROOT) +
                               "/tests/fixtures/kr232/nested_frames.kr232";
    if (!krdbg::kr232adapter::load_image(nested, {}, loaded, error)) {
        CHECK(false);
        return;
    }

    // What a loaded image means for this adapter: the PC, the sixteen general
    // registers, the four FP registers, the flags, and the first page of memory
    // (the vectors and the code the debugger will disassemble).
    std::uint64_t hash = 14695981039346656037ULL;
    hash = mix(hash, loaded.target->pc());
    for (int index = 0; index < 16; ++index) {
        krdbg::ScalarValue value;
        if (loaded.target->read_value("gpr", index, value)) {
            hash = mix(hash, value.bits);
        }
    }
    for (int index = 0; index < 4; ++index) {
        krdbg::ScalarValue value;
        if (loaded.target->read_value("fpr", index, value)) {
            hash = mix(hash, value.bits);
        }
    }
    std::uint64_t flags = 0;
    if (loaded.target->read_flags(flags)) {
        hash = mix(hash, flags);
    }
    std::uint8_t page[256] = {};
    if (loaded.target->read_memory(0, page)) {
        for (std::uint8_t byte : page) {
            hash = mix(hash, byte);
        }
    }
    const std::string text = format_hash(hash);
    const std::string path = std::string(KRDBG_GOLDEN_DIR) + "/kr232-loaded.hash";

    // The first run records the value; later runs assert it. Recording is what
    // makes the golden reviewable -- a later reader sees a recorded number, not a
    // check that would accept whatever the code produced.
    std::ifstream existing(path);
    if (!existing) {
        std::ofstream record(path);
        record << text << "\n";
        CHECK(false);  // recorded: run again to assert
        return;
    }
    std::string golden;
    std::getline(existing, golden);
    while (!golden.empty() && (golden.back() == '\r' || golden.back() == '\n')) {
        golden.pop_back();
    }
    CHECK_EQ(golden, text);
}

KRDBG_TEST(kr232_adapter_reads_a_local_through_the_frame) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string nested = std::string(KRDBG_SOURCE_ROOT) +
                               "/tests/fixtures/kr232/nested_frames.kr232";
    if (!krdbg::kr232adapter::load_image(nested, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.info.has_value());
    if (!loaded.info.has_value()) {
        return;
    }
    // One local, `x`, at -4 from the frame base: the parameter alloca coalesced
    // onto the ABI parameter home.
    CHECK(!loaded.info->variables.empty());
    bool saw_local = false;
    for (const krdbg::VariableInfo& variable : loaded.info->variables) {
        if (variable.location.kind != krdbg::LocationKind::FrameOffset) {
            continue;
        }
        saw_local = true;
        CHECK(variable.location.frame_offset == -4);
        CHECK(variable.size == 4U);
        CHECK_EQ(variable.name, std::string("x"));
    }
    CHECK(saw_local);

    // The disassembly label resolver reaches the same slot through the real
    // debug payload, not just the synthetic unit-test model.
    const krdbg::FunctionInfo* inner = nullptr;
    for (const krdbg::FunctionInfo& function : loaded.info->functions) {
        if (function.name == "inner") {
            inner = &function;
            break;
        }
    }
    CHECK(inner != nullptr);
    if (inner != nullptr) {
        bool saw_label = false;
        for (std::uint64_t address = inner->begin; address < inner->end;) {
            krdbg::InstructionView instruction;
            if (!loaded.target->disassemble(address, instruction) ||
                instruction.length == 0) {
                break;
            }
            if (instruction.has_frame_offset &&
                instruction.frame_offset == -4 &&
                krdbg::instruction_comment(*loaded.info, instruction) == "x") {
                saw_label = true;
                break;
            }
            address += instruction.length;
        }
        CHECK(saw_label);
    }
}

KRDBG_TEST(kr232_adapter_line_breakpoints_survive_a_reload) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const std::string nested = std::string(KRDBG_SOURCE_ROOT) +
                               "/tests/fixtures/kr232/nested_frames.kr232";
    if (!krdbg::kr232adapter::load_image(nested, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.info.has_value());
    if (!loaded.info.has_value() || loaded.info->lines.empty()) {
        return;
    }
    const std::string source = loaded.info->sources.front().path;
    const int line = loaded.info->lines.front().line;
    const std::uint64_t address = loaded.info->lines.front().address;

    // Reloading rebuilds the machine from the image the debugger opened; the
    // breakpoint is a line, so it must resolve again against the new payload.
    auto reload = [](krdbg::IDebugTarget& target, std::string& reload_error) {
        return target.reset(reload_error);
    };
    krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
    session.add_line_breakpoint(source, line);
    (void)session.run(1000000);
    CHECK_EQ(session.pc(), address);

    CHECK(session.restart(error));
    CHECK_EQ(session.breakpoints().size(), 1U);
    CHECK_EQ(session.pc(), session.info().lines.front().address);
    const krdbg::StopResult again = session.run(1000000);
    CHECK(again.kind == krdbg::StopKind::Retired ||
          again.kind == krdbg::StopKind::Halted);
    CHECK_EQ(session.pc(), address);
}
KRDBG_TEST(kr232_probe_environment) {
    std::ofstream out(std::string(KRDBG_SOURCE_ROOT) + "/build/kr232_env.txt");
#ifdef KRDBG_HAVE_KR232
    out << "define=1\n";
#else
    out << "define=0\n";
#endif
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    std::string seen;
    if (_dupenv_s(&value, &length, "KRDBG_KRC_PREFIX") == 0 && value != nullptr) {
        seen = value;
        std::free(value);
    }
    out << "prefix=" << seen << "\n";
#endif
    out << "marker=" << "kr232-block-present" << "\n";
}

KRDBG_TEST(kr232_adapter_reports_kernel_support) {
    // A caller decides before trying whether a kernel can be loaded here.
    CHECK(krdbg::kr232adapter::kernel_supported());

    // A program image based below user RAM is refused with the reason, which is
    // the same mistake the emulator names on its command line.
    krdbg::kr232adapter::LoadedProgram program;
    std::string error;
    const std::string loaded = std::string(KRDBG_SOURCE_ROOT) +
                               "/tests/fixtures/kr232/loaded.kr232";
    const bool ok = krdbg::kr232adapter::load_kernel(loaded, loaded, {}, program, error);
    CHECK(!ok);
    CHECK(!error.empty());
}

KRDBG_TEST(kr232_adapter_steps_a_kernel_program_through_a_syscall) {
    // The debugger loads the kernel, then the program it will enter, and steps
    // the program: its syscall leaves user mode, the kernel serves it, and the
    // program exits with the status the kernel returned.
    const std::string root = std::string(KRDBG_SOURCE_ROOT) + "/tests/fixtures/kr232/";
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_kernel(root + "kernel.kr232",
                                                     root + "userprint.kr232",
                                                     {}, loaded, error);
    CHECK(ok);
    if (!ok) {
        return;
    }
    CHECK(loaded.info.has_value());
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }

    // The kernel's entry is in kernel RAM; the program it enters is not.
    CHECK(loaded.target->pc() < 0x08000000u);
    auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
    std::unique_ptr<krdbg::IDebugTarget> owned = std::move(loaded.target);
    krdbg::IDebugTarget* raw = owned.get();
    krdbg::DebugSession session(std::move(owned), loaded.info, reload);
    const krdbg::StopResult stopped = session.run(1000000);
    CHECK(stopped.kind == krdbg::StopKind::Halted);
    // The program prints through the table and exits 3; the machine halts on SYS 0.
    krdbg::ScalarValue status;
    CHECK(raw->read_value("gpr", 2, status));
    CHECK_EQ(status.bits & 0xFFu, 3u);
    // Both images are in one machine: the kernel at 0, the program in user RAM.
    krdbg::InstructionView view;
    CHECK(raw->disassemble(0x08000000u, view));
    CHECK(!view.mnemonic.empty());
}

KRDBG_TEST(kr232_adapter_unhandled_syscall_reports_no_kernel_handler) {
    // A user program started without its kernel reaches no vector-9 handler.
    // The machine stops with the zero handler as PC; the stop message must name
    // the missing kernel handler rather than leave an anonymous "trap 9" at
    // PC 0 for the user to decode.
    const std::string root = std::string(KRDBG_SOURCE_ROOT) + "/tests/fixtures/kr232/";
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_image(root + "userprint.kr232", {}, loaded,
                                                    error);
    CHECK(ok);
    if (!ok || loaded.target == nullptr) {
        return;
    }
    const krdbg::StopResult stopped = loaded.target->run(1000000);
    CHECK(stopped.kind == krdbg::StopKind::Fault);
    CHECK_EQ(stopped.message,
             std::string("SYSCALL with no kernel handler (vector 9)"));
    CHECK_EQ(loaded.target->pc(), std::uint64_t{0});
    CHECK(stopped.fault.has_value());
    if (stopped.fault.has_value()) {
        CHECK(stopped.fault->pc != 0);
        CHECK(stopped.fault->reason == "system call");
        CHECK(!stopped.fault->has_address);
        const std::vector<krdbg::RawFrame> frames = loaded.target->unwind();
        CHECK(!frames.empty());
        if (!frames.empty()) {
            CHECK_EQ(frames.front().pc, stopped.fault->pc);
        }
    }
}

namespace {
std::vector<std::uint8_t> container_with_address_fault();
}

KRDBG_TEST(kr232_adapter_preserves_the_faulting_instruction_context) {
    const std::filesystem::path path =
        std::filesystem::current_path() / "krdbg_kr232_fault_context_test.kr232";
    const std::vector<std::uint8_t> image = container_with_address_fault();
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(image.data()),
                  static_cast<std::streamsize>(image.size()));
    }
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_image(path.string(), {}, loaded, error);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    CHECK(ok);
    if (!ok || loaded.target == nullptr) {
        return;
    }
    const krdbg::StopResult stopped = loaded.target->step_instruction();
    CHECK(stopped.kind == krdbg::StopKind::Fault);
    CHECK_EQ(stopped.message, std::string("trap 4 with no handler"));
    CHECK_EQ(loaded.target->pc(), std::uint64_t{0});
    CHECK(stopped.fault.has_value());
    if (stopped.fault.has_value()) {
        CHECK_EQ(stopped.fault->pc, std::uint64_t{0x0200});
        CHECK(stopped.fault->reason == "address error");
        CHECK(stopped.fault->has_address);
        CHECK_EQ(stopped.fault->address, std::uint64_t{0});
        const std::vector<krdbg::RawFrame> frames = loaded.target->unwind();
        CHECK(!frames.empty());
        if (!frames.empty()) {
            CHECK_EQ(frames.front().pc, stopped.fault->pc);
        }
    }
}

KRDBG_TEST(kr232_adapter_reset_restores_the_kernel_and_user_pair) {
    const std::string root = std::string(KRDBG_SOURCE_ROOT) + "/tests/fixtures/kr232/";
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_kernel(root + "kernel.kr232",
                                                     root + "userprint.kr232",
                                                     {}, loaded, error);
    CHECK(ok);
    if (!ok || loaded.target == nullptr) {
        return;
    }

    // At load the PC is the kernel's entry and R2 carries the entry of the
    // program load_kernel placed at the user image's base.
    krdbg::ScalarValue entry_value;
    CHECK(loaded.target->read_value("gpr", 2, entry_value));
    const std::uint64_t user_entry = entry_value.bits;
    const std::uint64_t kernel_entry = loaded.target->pc();
    CHECK(kernel_entry < 0x08000000u);
    CHECK(user_entry >= 0x08000000u);

    const auto step_until = [](krdbg::IDebugTarget& target, std::uint64_t address) {
        for (std::uint64_t step = 0; step < 1000000u; ++step) {
            if (target.pc() == address) {
                return true;
            }
            const krdbg::StopResult stopped = target.step_instruction();
            if (stopped.kind == krdbg::StopKind::Halted ||
                stopped.kind == krdbg::StopKind::Fault) {
                return false;
            }
        }
        return target.pc() == address;
    };
    CHECK(step_until(*loaded.target, user_entry));

    // RESET must rebuild the whole machine: the kernel, then the user program.
    // Restoring only the kernel image would leave the PC in kernel RAM with no
    // user image behind R2.
    CHECK(loaded.target->reset(error));
    CHECK_EQ(loaded.target->pc(), kernel_entry);
    CHECK(loaded.target->read_value("gpr", 2, entry_value));
    CHECK_EQ(entry_value.bits, user_entry);
    krdbg::InstructionView restored;
    CHECK(loaded.target->disassemble(0x08000000u, restored));
    CHECK(!restored.mnemonic.empty());

    // Stepping from the restored kernel reaches the user program again, and the
    // restored pair still runs the program to its exit status.
    CHECK(step_until(*loaded.target, user_entry));
    const krdbg::StopResult rerun = loaded.target->run(1000000);
    CHECK(rerun.kind == krdbg::StopKind::Halted);
    krdbg::ScalarValue exit_status;
    CHECK(loaded.target->read_value("gpr", 2, exit_status));
    CHECK_EQ(exit_status.bits & 0xFFu, 3u);
}
KRDBG_TEST(kr232_session_step_out_without_a_caller_stops) {
    // Before ENTER builds a frame, unwind publishes the current position as
    // frame zero. Step-out from the outermost frame must say so and stop, not
    // run to the step guard (M7.20).
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        return;
    }
    CHECK(loaded.target != nullptr);

    auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
    krdbg::DebugSession session(std::move(loaded.target), loaded.info, reload);
    CHECK_EQ(session.call_stack().size(), 1U);
    const std::uint64_t before = session.pc();
    const krdbg::StopResult result =
        session.step(krdbg::StepMode::InstructionOut);
    CHECK(result.kind == krdbg::StopKind::Interrupted);
    CHECK(result.message == "no caller frame");
    CHECK_EQ(session.pc(), before);
}
KRDBG_TEST(kr232_line_breakpoints_survive_restart_and_replace) {
    // M7.15: a line breakpoint and its enabled state must survive RESET (the
    // target's reset) and a rebuilt image (replace_target), with the line
    // re-resolved against the new debug payload.
    krdbg::kr232adapter::LoadedProgram first;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, first, error)) {
        return;
    }
    CHECK(first.target != nullptr);
    CHECK(first.info.has_value());
    if (!first.info.has_value()) {
        return;
    }
    const krdbg::LineInfo* chosen = nullptr;
    const krdbg::SourceFile* source = nullptr;
    for (const krdbg::LineInfo& line : first.info->lines) {
        for (const krdbg::SourceFile& candidate : first.info->sources) {
            if (candidate.id == line.source) {
                chosen = &line;
                source = &candidate;
                break;
            }
        }
        if (chosen != nullptr) {
            break;
        }
    }
    if (chosen == nullptr || source == nullptr) {
        return;
    }
    auto reload = [](krdbg::IDebugTarget& target, std::string& why) {
        return target.reset(why);
    };
    krdbg::DebugSession session(std::move(first.target), first.info, reload);
    const krdbg::BreakpointId id = session.add_line_breakpoint(
        source->path, static_cast<int>(chosen->line));
    CHECK(id != krdbg::kInvalidBreakpoint);
    session.set_breakpoint_enabled(id, false);

    CHECK(session.restart(error));
    std::vector<krdbg::BreakpointView> after = session.breakpoints();
    CHECK_EQ(after.size(), 1U);
    bool matched = false;
    for (const krdbg::BreakpointView& breakpoint : after) {
        if (breakpoint.id == id) {
            matched = true;
            CHECK(!breakpoint.enabled);
            CHECK(breakpoint.has_line);
            CHECK_EQ(breakpoint.line, static_cast<int>(chosen->line));
            CHECK(breakpoint.file == source->path);
        }
    }
    CHECK(matched);

    // A rebuilt image replaces the target and debug payload; the breakpoint
    // list and its disabled state must carry over and re-resolve.
    krdbg::kr232adapter::LoadedProgram second;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, second, error)) {
        return;
    }
    session.replace_target(std::move(second.target), second.info);
    after = session.breakpoints();
    CHECK_EQ(after.size(), 1U);
    if (!after.empty()) {
        CHECK(!after.front().enabled);
    }
    session.set_breakpoint_enabled(id, true);
    after = session.breakpoints();
    if (!after.empty()) {
        CHECK(after.front().enabled);
    }
}
namespace {

const krdbg::MemorySpan* find_span(const std::vector<krdbg::MemorySpan>& spans,
                                   const std::string& name) {
    for (const krdbg::MemorySpan& span : spans) {
        if (span.name == name) {
            return &span;
        }
    }
    return nullptr;
}

// A minimal `.kr232` with `.text` at 0x0200 and a type-8 nobits `.bss` at 0x0300
// with 0x20 bytes and no file payload (ADR 0058). Layout: 64-byte header, one
// text byte at 64, two 32-byte records at 65, string table (".text\0.bss\0") at
// 129, 140 bytes total; the CRC field is zero ("absent").
std::vector<std::uint8_t> container_with_nobits_bss() {
    std::vector<std::uint8_t> image(140, 0);
    const auto put16 = [&](std::size_t at, std::uint16_t value) {
        image[at] = static_cast<std::uint8_t>(value & 0xFF);
        image[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    };
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            image[at + shift / 8] =
                static_cast<std::uint8_t>((value >> shift) & 0xFF);
        }
    };
    image[0] = 'K';
    image[1] = '2';
    image[2] = '3';
    image[3] = '2';
    put16(4, 1);
    put16(6, 2);
    put32(12, 64);
    put32(16, 0x0200);
    put16(20, 3);
    put16(22, 2);
    put16(24, 5);
    put32(28, 0);
    put32(32, 65);
    put32(36, 129);
    put32(40, 11);
    put32(44, 140);
    image[64] = 0x71;  // nop
    put16(65 + 4, 1);  // .text: progbits
    put16(65 + 6, 5);
    put32(65 + 8, 0x0200);
    put32(65 + 12, 64);
    put32(65 + 16, 1);
    put16(65 + 20, 4);
    put32(97 + 0, 6);  // .bss: name offset 6
    put16(97 + 4, 8);  // nobits
    put16(97 + 6, 3);  // alloc | write
    put32(97 + 8, 0x0300);
    put32(97 + 12, 0);  // no payload
    put32(97 + 16, 0x20);
    put16(97 + 20, 4);
    constexpr char kNames[] = ".text\0.bss\0";
    for (std::size_t i = 0; i < 11; ++i) {
        image[129 + i] = static_cast<std::uint8_t>(kNames[i]);
    }
    return image;
}

// A minimal one-section executable with `ld r6, [r6]` at 0x0200. At reset R6
// is zero, so the first instruction reads address 0 and raises the unhandled
// address-error vector 4. Used to prove the adapter keeps the pre-trap PC.
std::vector<std::uint8_t> container_with_address_fault() {
    std::vector<std::uint8_t> image(104, 0);
    const auto put16 = [&](std::size_t at, std::uint16_t value) {
        image[at] = static_cast<std::uint8_t>(value & 0xFF);
        image[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    };
    const auto put32 = [&](std::size_t at, std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            image[at + shift / 8] =
                static_cast<std::uint8_t>((value >> shift) & 0xFF);
        }
    };
    image[0] = 'K';
    image[1] = '2';
    image[2] = '3';
    image[3] = '2';
    put16(4, 1);
    put16(6, 2);
    put32(12, 64);
    put32(16, 0x0200);
    put16(20, 3);
    put16(22, 1);
    put16(24, 5);
    put32(28, 0);
    put32(32, 66);
    put32(36, 98);
    put32(40, 6);
    put32(44, 104);
    image[64] = 0x8E;  // ld r6, [r6]
    image[65] = 0x66;
    put16(66 + 4, 1);  // .text progbits
    put16(66 + 6, 5);
    put32(66 + 8, 0x0200);
    put32(66 + 12, 64);
    put32(66 + 16, 2);
    put16(66 + 20, 4);
    constexpr char kNames[] = ".text\0";
    for (std::size_t i = 0; i < 6; ++i) {
        image[98 + i] = static_cast<std::uint8_t>(kNames[i]);
    }
    return image;
}

} // namespace

// Memory-usage phase 2: the container's allocated section records become
// code/data spans with the bytes the loader placed, and the machine's stack and
// device windows follow them. loaded.kr232's reset word stays at 0x0100; after
// the cross-TU startup change its code span is 0x0100-0x024E.
KRDBG_TEST(kr232_adapter_reports_memory_spans_from_the_loaded_image) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    CHECK(krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error));
    if (loaded.target == nullptr) {
        return;
    }
    const std::vector<krdbg::MemorySpan> spans = loaded.target->memory_usage();
    CHECK_EQ(spans.size(), 4U);

    const krdbg::MemorySpan* code = find_span(spans, "code");
    CHECK(code != nullptr);
    if (code != nullptr) {
        CHECK(code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(code->base, 0x0000'0100U);
        CHECK_EQ(code->reserved, 0x014EU);
        CHECK_EQ(code->used, 0x0051U);
        CHECK(code->used_known);
    }

    // The kernel stack runs from the first RAM byte to the reset SP at the top of
    // kernel RAM; a freshly loaded image has SP at that top (an empty stack).
    const krdbg::StackUsage usage = loaded.target->stack_usage();
    CHECK(usage.known());
    CHECK_EQ(usage.base, 0x0000'0100U);
    CHECK_EQ(usage.top, 0x0800'0000U);
    CHECK_EQ(usage.current, 0U);
    CHECK(!usage.peak_known);  // kr232 tracks no stack high-water mark
    const krdbg::MemorySpan* stack = find_span(spans, "stack");
    CHECK(stack != nullptr);
    if (stack != nullptr) {
        CHECK(stack->role == krdbg::MemoryRole::Stack);
        CHECK_EQ(stack->base, 0x0000'0100U);
        CHECK_EQ(stack->reserved, 0x07FF'FF00U);
        CHECK_EQ(stack->used, 0U);
        CHECK(stack->used_known);
    }

    // The framebuffer aperture and the device window are addressed memory, not
    // program memory.
    const krdbg::MemorySpan* framebuffer = find_span(spans, "framebuffer");
    CHECK(framebuffer != nullptr);
    if (framebuffer != nullptr) {
        CHECK_EQ(framebuffer->role, krdbg::MemoryRole::Other);
        CHECK_EQ(framebuffer->base, 0xFC00'0000U);
        CHECK_EQ(framebuffer->reserved, 0x0200'0000U);
        CHECK(!framebuffer->used_known);
    }
    const krdbg::MemorySpan* mmio = find_span(spans, "mmio");
    CHECK(mmio != nullptr);
    if (mmio != nullptr) {
        CHECK_EQ(mmio->role, krdbg::MemoryRole::Other);
        CHECK_EQ(mmio->base, 0xFFF0'0000U);
        CHECK_EQ(mmio->reserved, 0x000F'0000U);
        CHECK(!mmio->used_known);
    }
    // No heap exists outside the OS, and no fixture carries a BSS of non-zero
    // size (the container records a BSS section by its data length, which is
    // zero), so neither row is fabricated.
    CHECK(find_span(spans, "heap") == nullptr);
    CHECK(find_span(spans, "bss") == nullptr);
}

// L4: a type-8 nobits record carries a non-zero extent with no payload. The
// memory summary must report it as a BSS span instead of dropping it (the old
// writer emitted size 0 and the old reader grouped by the KRO type numbers, so a
// real `.bss` never appeared), and a type-1 progbits `.text` must stay code.
KRDBG_TEST(kr232_adapter_reports_a_nobits_section_as_bss) {
    // Keep the scratch image beside the test runner rather than in the user's
    // temp directory: some restricted Windows runners allow reading system temp
    // but deny creating a new executable-looking file there. The image is
    // removed immediately after the load attempt.
    const std::filesystem::path path =
        std::filesystem::current_path() / "krdbg_kr232_bss_span_test.kr232";
    const std::vector<std::uint8_t> image = container_with_nobits_bss();
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(image.data()),
                  static_cast<std::streamsize>(image.size()));
    }
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_image(path.string(), {}, loaded, error);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    CHECK(ok);
    if (!ok || loaded.target == nullptr) {
        CHECK(!error.empty());
        return;
    }
    const std::vector<krdbg::MemorySpan> spans = loaded.target->memory_usage();
    const krdbg::MemorySpan* bss = find_span(spans, "bss");
    CHECK(bss != nullptr);
    if (bss != nullptr) {
        CHECK(bss->role == krdbg::MemoryRole::Data);
        CHECK_EQ(bss->base, 0x0000'0300U);
        CHECK_EQ(bss->reserved, 0x20U);
        CHECK_EQ(bss->used, 0x20U);
        CHECK(bss->used_known);
    }
    const krdbg::MemorySpan* code = find_span(spans, "code");
    CHECK(code != nullptr);
    if (code != nullptr) {
        CHECK(code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(code->base, 0x0000'0200U);
        CHECK_EQ(code->reserved, 1U);
        CHECK_EQ(code->used, 1U);
    }
    // A type-1 progbits section is not automatically code: the synthetic container
    // has no data/rodata sections, so no such span is fabricated.
    CHECK(find_span(spans, "data") == nullptr);
}

// The stack row reports the window SP is in: the kernel stack until the kernel
// enters user code, then the user stack across user RAM.
KRDBG_TEST(kr232_adapter_stack_usage_follows_the_active_window) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    CHECK(krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error));
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.target;
    krdbg::ScalarValue sp;
    sp.bits = 0x07FF'0000U;
    sp.width = 32;
    CHECK(target.write_value("gpr", 15, sp));
    const krdbg::StackUsage kernel = target.stack_usage();
    CHECK(kernel.known());
    CHECK_EQ(kernel.base, 0x0000'0100U);
    CHECK_EQ(kernel.top, 0x0800'0000U);
    CHECK_EQ(kernel.current, 0x0800'0000U - 0x07FF'0000U);
    const std::vector<krdbg::MemorySpan> kernel_spans = target.memory_usage();
    const krdbg::MemorySpan* kernel_span = find_span(kernel_spans, "stack");
    CHECK(kernel_span != nullptr);
    if (kernel_span != nullptr) {
        CHECK_EQ(kernel_span->base, kernel.base);
        CHECK_EQ(kernel_span->used, kernel.current);
    }

    sp.bits = 0x0FFF'FFF0U;
    CHECK(target.write_value("gpr", 15, sp));
    const krdbg::StackUsage user = target.stack_usage();
    CHECK(user.known());
    CHECK_EQ(user.base, 0x0800'0000U);
    CHECK_EQ(user.top, 0x1000'0000U);
    CHECK_EQ(user.current, 0x10U);
    const std::vector<krdbg::MemorySpan> user_spans = target.memory_usage();
    const krdbg::MemorySpan* user_span = find_span(user_spans, "stack");
    CHECK(user_span != nullptr);
    if (user_span != nullptr) {
        CHECK_EQ(user_span->base, 0x0800'0000U);
        CHECK_EQ(user_span->reserved, 0x0800'0000U);
        CHECK_EQ(user_span->used, 0x10U);
    }
}

// A kernel session has two images in one machine, so the summary names them. The
// values are kernel.kr232's and userprint.kr232's own section records; the kernel
// grew when its pointer-argument calls began validating their whole user block
// (RT-01 R1), so the kernel code/data spans track the rebuilt fixture.
KRDBG_TEST(kr232_adapter_kernel_pair_memory_spans_name_both_images) {
    const std::string root = std::string(KRDBG_SOURCE_ROOT) + "/tests/fixtures/kr232/";
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    CHECK(krdbg::kr232adapter::load_kernel(root + "kernel.kr232",
                                           root + "userprint.kr232", {}, loaded,
                                           error));
    if (loaded.target == nullptr) {
        return;
    }
    const std::vector<krdbg::MemorySpan> spans = loaded.target->memory_usage();
    CHECK_EQ(spans.size(), 7U);

    const krdbg::MemorySpan* kernel_code = find_span(spans, "kernel code");
    CHECK(kernel_code != nullptr);
    if (kernel_code != nullptr) {
        CHECK(kernel_code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(kernel_code->base, 0x0000'0100U);
        CHECK_EQ(kernel_code->reserved, 0x0557U);
        CHECK_EQ(kernel_code->used, 0x045BU);
        CHECK(kernel_code->used_known);
    }
    const krdbg::MemorySpan* kernel_data = find_span(spans, "kernel data");
    CHECK(kernel_data != nullptr);
    if (kernel_data != nullptr) {
        CHECK_EQ(kernel_data->base, 0x0000'0658U);
        CHECK_EQ(kernel_data->reserved, 0x1CU);
        CHECK_EQ(kernel_data->used, 0x1CU);
        CHECK(kernel_data->used_known);
    }
    const krdbg::MemorySpan* user_code = find_span(spans, "user code");
    CHECK(user_code != nullptr);
    if (user_code != nullptr) {
        CHECK_EQ(user_code->base, 0x0800'0000U);
        CHECK_EQ(user_code->reserved, 0x13U);
        CHECK_EQ(user_code->used, 0x13U);
        CHECK(user_code->used_known);
    }
    const krdbg::MemorySpan* user_data = find_span(spans, "user data");
    CHECK(user_data != nullptr);
    if (user_data != nullptr) {
        CHECK_EQ(user_data->base, 0x0800'0014U);
        CHECK_EQ(user_data->reserved, 5U);
        CHECK_EQ(user_data->used, 5U);
    }

    // The pair starts on the kernel stack, with the program's entry in R2.
    const krdbg::StackUsage usage = loaded.target->stack_usage();
    CHECK(usage.known());
    CHECK_EQ(usage.base, 0x0000'0100U);
    CHECK_EQ(usage.top, 0x0800'0000U);
    CHECK_EQ(usage.current, 0U);
}

// Cross-adapter parity: the kr32, kr216 and kr232 suites run the same scripted
// display/input transcript from adapter_display_parity.h and compare it to one
// shared expected value. The adapters serve the common krcm terminal through the
// shared krdbg::GuestTextDisplay; kr232 is the one machine whose binding adds the
// keyboard-page mirror on top of it, and that mirror must not change the shared
// transcript.
KRDBG_TEST(kr232_adapter_display_parity_with_the_family) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(fixture_path(), {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }
    CHECK_DISPLAY_PARITY(*display);
}

// The user-visible sleep/display interaction: a real printf+sleep program under
// the KR232 adapter must yield to the debugger at each positive sleep, with the
// line printed before the sleep already on DISPLAY and the next line not yet
// printed. The adapter's sleep hook is driven through the host build chain so
// the row runs the actual sleep-print sample rather than a synthetic stub.
KRDBG_TEST(kr232_adapter_sleep_yields_to_the_debugger) {
    std::string prefix;
#if defined(_WIN32)
    char* prefix_value = nullptr;
    std::size_t prefix_length = 0;
    if (_dupenv_s(&prefix_value, &prefix_length, "KRDBG_KRC_PREFIX") == 0 &&
        prefix_value != nullptr) {
        prefix = prefix_value;
        std::free(prefix_value);
    }
#else
    const char* prefix_value = std::getenv("KRDBG_KRC_PREFIX");
    prefix = prefix_value == nullptr ? std::string{} : prefix_value;
#endif
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        CHECK(false);
        return;
    }
    const std::filesystem::path root =
        std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path();
    krdbg::host::BuildChain chain(paths);
    krdbg::host::BuildOptions build;
    build.target = "kr232";
    build.source_root = root.string();
    const krdbg::host::BuildResult built =
        chain.build(root / "krc" / "examples" / "sleep-print.cpp", build);
    CHECK(built.ok);
    if (!built.ok) {
        return;
    }
    krdbg::kr232adapter::LoadedProgram loaded;
    if (!krdbg::kr232adapter::load_image(built.image.string(), {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    if (loaded.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = loaded.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }

    // The loop prints "Slept for 0" then sleep(100) yields. Before the sleep
    // finishes, line 0 is on DISPLAY and line 100 is not.
    bool first_yield = false;
    for (int step = 0; step < 5000000; ++step) {
        const krdbg::StopResult stop = loaded.target->step_instruction();
        if (stop.kind == krdbg::StopKind::Budget && stop.message == "sleep") {
            const std::string screen = display_text(display);
            CHECK(screen.find("Slept for 0 milliseconds") != std::string::npos);
            CHECK(screen.find("Slept for 100 milliseconds") == std::string::npos);
            first_yield = true;
            break;
        }
        if (stop.kind == krdbg::StopKind::Halted ||
            stop.kind == krdbg::StopKind::Fault) {
            break;
        }
    }
    CHECK(first_yield);

    // Let the 100 ms sleep finish; the line after it must be visible before the
    // next (200 ms) sleep yields.
    bool second_yield = false;
    for (int step = 0; step < 5000000; ++step) {
        const krdbg::StopResult stop = loaded.target->step_instruction();
        if (stop.kind == krdbg::StopKind::Budget && stop.message == "sleep") {
            const std::string screen = display_text(display);
            if (screen.find("Slept for 100 milliseconds") != std::string::npos) {
                second_yield = true;
                break;
            }
            continue;
        }
        if (stop.kind == krdbg::StopKind::Halted ||
            stop.kind == krdbg::StopKind::Fault) {
            break;
        }
    }
    CHECK(second_yield);
}
