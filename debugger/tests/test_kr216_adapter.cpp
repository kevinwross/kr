#include "test_framework.h"

#include "adapter_display_parity.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "krdbg/disassembly.h"
#include "krdbg/session.h"
#include "kr216_adapter.h"

namespace {

// The fixtures record their source paths relative to the repository root, and the
// debugger's default source root is that checkout root, so a test resolves them the
// way the demo does by default.
std::string repository_root() {
    return std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path().string();
}

krdbg::kr216adapter::Options options() {
    krdbg::kr216adapter::Options value;
    value.source_roots = {repository_root()};
    return value;
}

std::string fixture(const char* name) {
    return std::string(KRDBG_KR216_FIXTURE_DIR) + "/" + name;
}

struct Loaded {
    krdbg::kr216adapter::LoadedProgram program;
    std::string error;
    bool ok = false;
};

Loaded load(const char* name) {
    Loaded loaded;
    loaded.ok = krdbg::kr216adapter::load_image(fixture(name), options(),
                                                loaded.program, loaded.error);
    return loaded;
}

// Writes a throwaway file under the system temp directory and deletes it on
// destruction, so a refusal test never leaves a fixture behind.
class TempFile {
public:
    TempFile(const std::string& name, const std::string& contents) {
        path_ = std::filesystem::temp_directory_path() / name;
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        output.write(contents.data(),
                     static_cast<std::streamsize>(contents.size()));
    }
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    std::string path() const { return path_.string(); }

private:
    std::filesystem::path path_;
};

const krdbg::FunctionInfo* find_function(const krdbg::DebugInfo& info,
                                         const std::string& name) {
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.name == name) {
            return &function;
        }
    }
    return nullptr;
}

// A global's address as the payload records it, so a test does not pin the image
// layout the compiler happened to produce.
std::uint64_t symbol_address(const krdbg::DebugInfo& info, const std::string& name) {
    for (const krdbg::SymbolInfo& symbol : info.symbols) {
        if (symbol.name == name) {
            return symbol.address;
        }
    }
    return 0;
}

// A function by display name at or after `begin`: the fixture records the
// compiler's wrapper main and the user main under the same name.
const krdbg::FunctionInfo* find_function_named_from(const krdbg::DebugInfo& info,
                                                    const std::string& name,
                                                    std::uint64_t begin) {
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.name == name && function.begin >= begin) {
            return &function;
        }
    }
    return nullptr;
}

// The offset the adapter publishes for a named frame variable, or 0 when the
// record is absent. The loader has already negated the producer's distance.
bool variable_frame_offset(const krdbg::DebugInfo& info,
                           std::string_view function_name,
                           std::string_view variable_name,
                           std::int64_t& offset) {
    for (const krdbg::VariableInfo& variable : info.variables) {
        if (variable.function == function_name && variable.name == variable_name &&
            variable.location.kind == krdbg::LocationKind::FrameOffset) {
            offset = variable.location.frame_offset;
            return true;
        }
    }
    return false;
}

// The four-digit uppercase address form the kr216 disassembler prints.
std::string hex16(std::uint64_t value) {
    char buffer[16] = {};
    std::snprintf(buffer, sizeof buffer, "0x%04X", static_cast<unsigned>(value));
    return buffer;
}

} // namespace

// The committed container is a K216 image with a KDBG payload. This test is the
// adapter's answer to "what does the kr216 layout say?": widths, groups, flags,
// memory regions, one core and the console that is kr216's only device.
KRDBG_TEST(kr216_adapter_loads_container_and_layout) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        CHECK(!loaded.error.empty());
        return;
    }
    CHECK(loaded.program.debug_path == krdbg::kr216adapter::DebugPath::Kdbg);
    CHECK(loaded.program.info.has_value());
    if (loaded.program.info.has_value()) {
        // kr216 image.h fixes the container target ID at 4 and a 2-byte pointer.
        CHECK_EQ(loaded.program.info->target_id, 4U);
        CHECK_EQ(loaded.program.info->pointer_bits, 16U);
        CHECK_EQ(loaded.program.info->compiler, std::string("kr216"));
        CHECK(!loaded.program.info->sources.empty());
        for (const krdbg::SourceFile& source : loaded.program.info->sources) {
            CHECK(std::filesystem::exists(source.path));
        }
    }

    krdbg::IDebugTarget& target = *loaded.program.target;
    const krdbg::TargetLayout& layout = target.layout(0);
    CHECK_EQ(layout.name, std::string("KR216"));
    CHECK_EQ(layout.address_bits, 16U);
    CHECK_EQ(layout.pointer_bits, 16U);
    CHECK(layout.variable_instruction_length);
    // kr216 has a console (the three-register port) and no video device, and its
    // shared krcm::display terminal is the DISPLAY device.
    CHECK(layout.has_com_port);
    CHECK(layout.has_text_display);
    CHECK(!layout.has_framebuffer);
    CHECK(target.video() == nullptr);
    CHECK(target.com_port() != nullptr);
    krdbg::ITextDisplay* display = target.text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        krdbg::TextDisplayView view;
        CHECK(display->frame(view));
        CHECK_EQ(view.rows, 30);
        CHECK_EQ(view.cols, 80);
        CHECK_EQ(view.cells.size(),
                 static_cast<std::size_t>(view.rows) *
                     static_cast<std::size_t>(view.cols));
        CHECK(view.cursor.visible);
        // A fresh machine's grid is blank white on black.
        CHECK(view.cells[0].code == 0);
        CHECK_EQ(view.cells[0].foreground, 0xFFFFFFFFU);
        CHECK_EQ(view.cells[0].background, 0xFF000000U);
    }

    // One core context, selected by the session.
    const std::vector<krdbg::ContextInfo> contexts = target.contexts();
    CHECK_EQ(contexts.size(), 1U);
    if (!contexts.empty()) {
        CHECK(contexts.front().kind == krdbg::ContextKind::Core);
        CHECK_EQ(contexts.front().pc, target.pc());
        CHECK(target.select_context(contexts.front().id));
        CHECK_EQ(target.current_context(), contexts.front().id);
        CHECK(!target.select_context(contexts.front().id + 1U));
    }

    // R0 and R1 are the instruction set's constants and read-only; every other
    // general register is writable. The special rows carry the ISA's names.
    const krdbg::RegisterGroup* gpr = nullptr;
    const krdbg::RegisterGroup* fpr = nullptr;
    const krdbg::RegisterGroup* core = nullptr;
    const krdbg::RegisterGroup* flags_group = nullptr;
    for (const krdbg::RegisterGroup& group : layout.groups) {
        if (group.id == "gpr") {
            gpr = &group;
        } else if (group.id == "fpr") {
            fpr = &group;
        } else if (group.id == "core") {
            core = &group;
        } else if (group.kind == krdbg::GroupKind::Flags) {
            flags_group = &group;
        }
    }
    CHECK(gpr != nullptr);
    CHECK(fpr != nullptr);
    CHECK(core != nullptr);
    CHECK(flags_group != nullptr);
    if (gpr != nullptr) {
        CHECK_EQ(gpr->registers.size(), 16U);
        CHECK_EQ(gpr->registers[0].label, std::string("R0"));
        CHECK_EQ(gpr->registers[1].label, std::string("R1"));
        CHECK(!gpr->registers[0].writable);
        CHECK(!gpr->registers[1].writable);
        for (std::size_t index = 2; index < gpr->registers.size(); ++index) {
            CHECK(gpr->registers[index].writable);
        }
        CHECK_EQ(gpr->registers[11].label, std::string("FLAGS"));
        CHECK(gpr->registers[11].role == krdbg::RegisterRole::Flags);
        CHECK_EQ(gpr->registers[12].label, std::string("EFP"));
        CHECK_EQ(gpr->registers[13].label, std::string("FP"));
        CHECK(gpr->registers[13].role == krdbg::RegisterRole::Fp);
        CHECK_EQ(gpr->registers[14].label, std::string("PC"));
        CHECK(gpr->registers[14].role == krdbg::RegisterRole::Pc);
        CHECK_EQ(gpr->registers[15].label, std::string("SP"));
        CHECK(gpr->registers[15].role == krdbg::RegisterRole::Sp);
        for (const krdbg::RegisterDef& definition : gpr->registers) {
            CHECK_EQ(definition.bits, 16U);
        }
    }
    if (fpr != nullptr) {
        CHECK_EQ(fpr->registers.size(), 4U);
        for (const krdbg::RegisterDef& definition : fpr->registers) {
            CHECK_EQ(definition.bits, 64U);
            CHECK(definition.format == krdbg::ValueFormat::Float64);
        }
    }
    if (core != nullptr) {
        // pc, sp, fp, efp, flags, cycles and retired, in read_value's order.
        CHECK_EQ(core->registers.size(), 7U);
        CHECK(!core->registers[5].writable);
        CHECK(!core->registers[6].writable);
    }
    // The FLAGS panel renders one row per bit and must agree with layout.flags.
    if (flags_group != nullptr) {
        CHECK_EQ(flags_group->registers.size(), 6U);
        CHECK_EQ(flags_group->registers.size(), layout.flags.size());
        for (std::size_t index = 0; index < layout.flags.size(); ++index) {
            CHECK_EQ(flags_group->registers[index].id, layout.flags[index].id);
            CHECK_EQ(flags_group->registers[index].label,
                     layout.flags[index].label);
            CHECK_EQ(layout.flags[index].bit, index);
            CHECK(layout.flags[index].writable);
        }
    }

    // Memory is the image's allocated sections, and the entry names an
    // executable region rather than an address the loader guessed.
    CHECK(!layout.memory.empty());
    bool entry_executable = false;
    for (const krdbg::MemoryRegion& region : layout.memory) {
        CHECK(region.readable);
        CHECK(region.size > 0U);
        if (region.executable && region.base <= target.pc() &&
            target.pc() < region.base + region.size) {
            entry_executable = true;
        }
    }
    CHECK(entry_executable);
}

// R11's reserved bits and the constant registers read as the ISA says they do;
// a debugger write cannot put a bit in the architecture that cannot hold it.
KRDBG_TEST(kr216_adapter_constants_and_flag_masks) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;

    krdbg::ScalarValue value;
    CHECK(target.read_value("gpr", 0, value));
    CHECK_EQ(value.bits, 0U);
    CHECK(target.read_value("gpr", 1, value));
    CHECK_EQ(value.bits, 1U);
    value.bits = 0xFFFF;
    CHECK(!target.write_value("gpr", 0, value));
    CHECK(!target.write_value("gpr", 1, value));
    CHECK(target.read_value("gpr", 1, value));
    CHECK_EQ(value.bits, 1U);

    // R11 is the flags word: its reserved bits 6-15 read as zero and a write is
    // masked to the six architectural bits.
    value.bits = 0xFFFF;
    CHECK(target.write_value("gpr", 11, value));
    CHECK(target.read_value("gpr", 11, value));
    CHECK_EQ(value.bits, 0x3FU);
    CHECK_EQ(value.width, 16U);
    CHECK(target.write_flags(0xFFFF));
    std::uint64_t flags = 0;
    CHECK(target.read_flags(flags));
    CHECK_EQ(flags, 0x3FU);
    // Every flag row reads the bit the word holds.
    for (int index = 0; index < 6; ++index) {
        CHECK(target.read_value("flags", index, value));
        CHECK_EQ(value.width, 1U);
        CHECK_EQ(value.bits, (flags >> static_cast<unsigned>(index)) & 1U);
    }
    CHECK(!target.read_value("flags", 6, value));
    CHECK(!target.write_value("flags", 6, value));
    // One flag write changes one bit.
    CHECK(target.write_flags(0));
    krdbg::ScalarValue one;
    one.bits = 1;
    one.width = 1;
    CHECK(target.write_value("flags", 3, one));
    CHECK(target.read_flags(flags));
    CHECK_EQ(flags, std::uint64_t{1} << 3);

    // The FP registers hold a binary64 bit pattern unchanged.
    value.bits = 0xC004000000000000ULL;  // -2.5
    CHECK(target.write_value("fpr", 2, value));
    CHECK(target.read_value("fpr", 2, value));
    CHECK_EQ(value.bits, 0xC004000000000000ULL);
    CHECK_EQ(value.width, 64U);

    // The core rows mirror the architectural registers.
    CHECK(target.read_value("core", 0, value));
    CHECK_EQ(value.bits, target.pc());
    CHECK(target.read_value("core", 1, value));
    CHECK(target.read_value("gpr", 15, one));
    CHECK_EQ(value.bits, one.bits);
    CHECK(target.read_value("core", 4, value));
    CHECK_EQ(value.bits, std::uint64_t{1} << 3);  // the V bit set above
    value.bits = 0x1234;
    CHECK(target.write_value("core", 0, value));
    CHECK_EQ(target.pc(), 0x1234U);
    CHECK(!target.write_value("core", 6, value));  // retired is read-only
}

// Execution: a step retires one instruction, a budget run reports the stop
// reason, the halted machine keeps its reason, and reset rebuilds the image.
KRDBG_TEST(kr216_adapter_steps_runs_and_resets) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const std::uint64_t entry = target.pc();
    CHECK(entry != 0U);

    const std::uint64_t before = target.instructions_executed();
    const krdbg::StopResult first = target.step_instruction();
    CHECK(first.kind == krdbg::StopKind::Retired);
    CHECK(target.instructions_executed() == before + 1U);
    CHECK(target.pc() != entry);

    // set_pc moves the PC, and the next step executes from the new address.
    CHECK(target.set_pc(entry));
    CHECK_EQ(target.pc(), entry);
    CHECK(target.step_instruction().kind == krdbg::StopKind::Retired);
    CHECK(target.pc() != entry);

    // A one-instruction budget reports Budget, not a stop reason.
    const krdbg::StopResult budget = target.run(1);
    CHECK(budget.kind == krdbg::StopKind::Budget);

    // The program returns 3 and crt0 exits with it.
    const krdbg::StopResult halted = target.run(1000000);
    CHECK(halted.kind == krdbg::StopKind::Halted);
    CHECK(halted.message == "target exited with code 3");
    CHECK(target.halted());
    CHECK(target.step_instruction().kind == krdbg::StopKind::Halted);
    CHECK(target.run(1).kind == krdbg::StopKind::Halted);
    krdbg::ScalarValue status;
    CHECK(target.read_value("gpr", 2, status));
    CHECK_EQ(status.bits, 3U);
    const std::uint64_t retired = target.instructions_executed();
    CHECK(retired > 0U);

    // A scratch write outside the image's sections survives nothing: reset is a
    // fresh load of the same image, so the stack and scratch RAM start clean.
    const std::uint8_t mark[2] = {0x5A, 0xA5};
    CHECK(target.write_memory(0x9000, mark));
    CHECK(target.set_pc(0x1234));

    std::string error;
    CHECK(target.reset(error));
    CHECK(error.empty());
    CHECK(!target.halted());
    CHECK_EQ(target.pc(), entry);
    CHECK_EQ(target.instructions_executed(), 0U);
    std::uint8_t read_back[2] = {0xFF, 0xFF};
    CHECK(target.read_memory(0x9000, read_back));
    CHECK_EQ(read_back[0], 0U);
    CHECK_EQ(read_back[1], 0U);

    // Reset restores an executable image, not only the CPU state.
    CHECK_EQ(target.run(1000000).message, std::string("target exited with code 3"));
}

// kr216 is variable length: a disassembly row advances by the decoded length,
// not a fixed alignment, and the bytes are the instruction's own.
KRDBG_TEST(kr216_adapter_disassembles_variable_lengths) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;

    // RET, SYS, LD Rd,#imm16, a compact LD, and ENTER #16: one to four bytes.
    const std::uint8_t code[] = {0x70, 0x73, 0x52, 0x34, 0x12,
                                 0x8E, 0x23, 0xF7, 0x10, 0x00};
    const std::uint64_t scratch = 0x400;
    CHECK(target.write_memory(scratch, code));

    krdbg::InstructionView view;
    CHECK(target.disassemble(scratch, view));
    CHECK_EQ(view.mnemonic, std::string("ret"));
    CHECK_EQ(view.length, 1U);
    CHECK_EQ(view.bytes[0], 0x70U);

    CHECK(target.disassemble(scratch + 1, view));
    CHECK_EQ(view.mnemonic, std::string("sys"));
    CHECK_EQ(view.length, 1U);

    CHECK(target.disassemble(scratch + 2, view));
    CHECK_EQ(view.mnemonic, std::string("ld"));
    CHECK_EQ(view.length, 3U);
    CHECK_EQ(view.bytes[0], 0x52U);
    CHECK_EQ(view.bytes[1], 0x34U);
    CHECK_EQ(view.bytes[2], 0x12U);

    CHECK(target.disassemble(scratch + 5, view));
    CHECK_EQ(view.length, 2U);
    CHECK_EQ(view.mnemonic, std::string("ld"));

    CHECK(target.disassemble(scratch + 7, view));
    CHECK_EQ(view.mnemonic, std::string("enter"));
    CHECK_EQ(view.length, 4U);

    // Reserved encodings become a one-byte row that names the byte in hex.
    const std::uint8_t reserved[] = {0xF2, 0x00};
    CHECK(target.write_memory(scratch + 16, reserved));
    CHECK(target.disassemble(scratch + 16, view));
    CHECK_EQ(view.mnemonic, std::string(".byte"));
    CHECK_EQ(view.length, 1U);
    CHECK_EQ(view.operands, std::string("0xf2"));

    // The walk the disassembly pane performs advances by each row's length and
    // lands exactly where the source's next statement begins.
    std::uint64_t address = scratch;
    for (int row = 0; row < 5; ++row) {
        krdbg::InstructionView step;
        CHECK(target.disassemble(address, step));
        CHECK(step.length >= 1U);
        address += step.length;
    }
    CHECK_EQ(address, scratch + 11U);

    CHECK(!target.disassemble(0x10000ULL, view));
}

// The debugger disassembles with the instruction's address, so a relative branch
// renders and exposes its absolute target, and the view carries the structured
// operands the shared label resolver consumes.
KRDBG_TEST(kr216_adapter_resolves_branch_targets_and_constants) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr ||
        !loaded.program.info.has_value()) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const std::uint64_t scratch = 0x400;

    // `beq +6` at 0x0400 resolves to 0x0408; without the address it would stay
    // `+0x6` for the executor.
    const std::uint8_t code[] = {0xA0, 0x06,                    // beq +6
                                 0xD0, 0x00, 0x02,              // call 0x0200
                                 0x52, 0x34, 0x12,              // ld r2, #0x1234
                                 0x66, 0x00, 0x40,              // ld r6, [0x4000]
                                 0xC0, 0x4F, 0x03};             // ld r4, [sp+0x3]
    CHECK(target.write_memory(scratch, code));

    krdbg::InstructionView view;
    CHECK(target.disassemble(scratch, view));
    CHECK_EQ(view.mnemonic, std::string("beq"));
    CHECK(view.has_target);
    CHECK_EQ(view.target, scratch + 2U + 6U);
    CHECK_EQ(view.operands, hex16(scratch + 2U + 6U));

    CHECK(target.disassemble(scratch + 2, view));
    CHECK_EQ(view.mnemonic, std::string("call"));
    CHECK(view.has_target);
    CHECK_EQ(view.target, 0x0200U);
    CHECK_EQ(view.operands, std::string("0x0200"));

    // A 16-bit literal and an absolute address operand are constants for a
    // global-symbol lookup.
    CHECK(target.disassemble(scratch + 5, view));
    CHECK(view.has_constant);
    CHECK_EQ(view.constant, 0x1234U);
    CHECK(!view.has_target);
    CHECK_EQ(view.operands, std::string("r2, #0x1234"));
    CHECK(target.disassemble(scratch + 8, view));
    CHECK(view.has_constant);
    CHECK_EQ(view.constant, 0x4000U);
    CHECK_EQ(view.operands, std::string("r6, [0x4000]"));

    // `[sp+0x3]` is a frame access, but 0x0400 names no debug function in this
    // fixture, so there is no frame size to map the slot and it stays unlabelled.
    CHECK(target.disassemble(scratch + 11, view));
    CHECK_EQ(view.operands, std::string("r4, [sp+0x3]"));
    CHECK(!view.has_frame_offset);
}

// A function entry, a global name and an interior branch through the real adapter
// and the real KDBG payload: the resolver consumes the structured fields, not the
// rendered text.
KRDBG_TEST(kr216_adapter_labels_functions_and_globals) {
    Loaded loaded = load("session.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr ||
        !loaded.program.info.has_value()) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const krdbg::DebugInfo& info = *loaded.program.info;
    const krdbg::FunctionInfo* outer = find_function(info, "outer");
    const krdbg::FunctionInfo* add = find_function(info, "add");
    CHECK(outer != nullptr);
    CHECK(add != nullptr);
    if (outer == nullptr || add == nullptr) {
        return;
    }

    // outer calls add: the resolved target names the callee.
    const std::uint64_t counter = symbol_address(info, "g_counter");
    CHECK(counter != 0U);
    bool saw_target = false;
    bool saw_global = false;
    for (std::uint64_t address = outer->begin; address < outer->end;) {
        krdbg::InstructionView view;
        if (!target.disassemble(address, view) || view.length == 0) {
            break;
        }
        if (view.has_target && view.target == add->begin) {
            saw_target = true;
            CHECK_EQ(view.operands, hex16(add->begin));
            CHECK_EQ(krdbg::instruction_comment(info, view), std::string("add"));
        }
        // outer loads the address of the g_counter global.
        if (view.has_constant && view.constant == counter) {
            saw_global = true;
            CHECK_EQ(krdbg::instruction_comment(info, view), std::string("g_counter"));
        }
        address += view.length;
    }
    CHECK(saw_target);
    CHECK(saw_global);

    // A branch inside the current function is not labelled: the panel already shows
    // where it goes. The encoding is hand-written so the test does not depend on the
    // optimizer leaving an interior jump in a fixture: `bra +0` at add's entry jumps
    // two bytes ahead, still inside add.
    const std::uint8_t interior[] = {0xBE, 0x00};
    CHECK(target.write_memory(add->begin, interior));
    krdbg::InstructionView inside;
    CHECK(target.disassemble(add->begin, inside));
    CHECK(inside.has_target);
    CHECK_EQ(inside.target, add->begin + 2U);
    CHECK(krdbg::instruction_comment(info, inside).empty());
}

// The frame-slot labels: the kr216 producer records a distance from the frame's
// top, the adapter negates it to a frame-pointer-relative offset, and an SP-based
// operand is mapped the same way through the function's ENTER frame size.
KRDBG_TEST(kr216_adapter_labels_frame_slots) {
    Loaded loaded = load("session.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr ||
        !loaded.program.info.has_value()) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const krdbg::DebugInfo& info = *loaded.program.info;
    const krdbg::FunctionInfo* add = find_function(info, "add");
    CHECK(add != nullptr);
    if (add == nullptr) {
        return;
    }

    // At -O0 the ABI puts parameters a and b in slots 0 and 2, and the producer
    // records each as a distance from the frame's top; the adapter publishes the
    // negated, frame-pointer-relative offset and the resolver names them. The
    // expected offsets are derived from the payload, not pinned to one frame size.
    const std::int64_t frame = static_cast<std::int64_t>(add->frame);
    CHECK(frame > 0);
    bool saw_parameter = false;
    bool saw_second = false;
    for (std::uint64_t address = add->begin; address < add->end;) {
        krdbg::InstructionView view;
        if (!target.disassemble(address, view) || view.length == 0) {
            break;
        }
        if (view.has_frame_offset && view.frame_offset == -frame) {
            saw_parameter = true;
            CHECK(view.operands.find("sp+0x0") != std::string::npos);
            CHECK_EQ(krdbg::instruction_comment(info, view), std::string("a"));
        }
        if (view.has_frame_offset && view.frame_offset == -(frame - 2)) {
            saw_second = true;
            CHECK_EQ(krdbg::instruction_comment(info, view), std::string("b"));
        }
        address += view.length;
    }
    CHECK(saw_parameter);
    CHECK(saw_second);

    // A slot with no variable stays unlabelled: address a compiler temporary and
    // the resolver finds no name. The slot is chosen against the recorded
    // variables so the assertion does not silently collide with one.
    std::vector<std::int64_t> recorded_offsets;
    for (const krdbg::VariableInfo& variable : info.variables) {
        if (variable.function == add->identity() &&
            variable.location.kind == krdbg::LocationKind::FrameOffset) {
            recorded_offsets.push_back(variable.location.frame_offset);
        }
    }
    const auto owned = [&recorded_offsets](std::int64_t offset) {
        return std::find(recorded_offsets.begin(), recorded_offsets.end(), offset) !=
               recorded_offsets.end();
    };
    std::int64_t slot = 4;
    while (slot < frame && owned(slot - frame)) {
        slot += 2;
    }
    CHECK(!owned(slot - frame));
    const std::uint8_t temporary[] = {0xC1, 0x2F, static_cast<std::uint8_t>(slot)};
    CHECK(target.write_memory(add->begin, temporary));
    krdbg::InstructionView view;
    CHECK(target.disassemble(add->begin, view));
    CHECK(view.has_frame_offset);
    CHECK_EQ(view.frame_offset, slot - frame);
    CHECK(krdbg::instruction_comment(info, view).empty());

    // The code generator addresses slots through SP and folds only some of them
    // into `[sp+N]`; the FP form maps directly. A hand-written `st [fp-0x2], r2`
    // inside add names the same slot as the recorded `sum` local (its recorded
    // distance from the frame's top is 2).
    const std::uint8_t store[] = {0xC1, 0x2D, 0xFE};
    const std::uint64_t address = add->end - 3;
    CHECK(target.write_memory(address, store));
    CHECK(target.disassemble(address, view));
    CHECK_EQ(view.operands, std::string("[fp-0x2], r2"));
    CHECK(view.has_frame_offset);
    CHECK_EQ(view.frame_offset, static_cast<std::int64_t>(-2));
    CHECK_EQ(krdbg::instruction_comment(info, view), std::string("sum"));
}

// The -O1 fixture's code generator folds frame arithmetic into direct `[SP+N]`
// operands and `LEA`, which makes slots labelable that -O0 reaches through a
// scratch register. Every folded operand must name the variable its frame record
// does, including the byte forms and the address-forming LEA.
KRDBG_TEST(kr216_adapter_labels_optimized_frame_slots) {
    Loaded loaded = load("session_o1.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr ||
        !loaded.program.info.has_value()) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const krdbg::DebugInfo& info = *loaded.program.info;
    const krdbg::FunctionInfo* user_main = find_function_named_from(info, "main", 0);
    const krdbg::FunctionInfo* add = find_function(info, "add");
    const krdbg::FunctionInfo* outer = find_function(info, "outer");
    CHECK(user_main != nullptr);
    CHECK(add != nullptr);
    CHECK(outer != nullptr);
    if (user_main == nullptr || add == nullptr || outer == nullptr) {
        return;
    }

    // Walks one function and checks every frame-operand label against the frame
    // records the payload carries, then requires the expected names to appear on a
    // direct load/store and (where the folded code forms an address) on a LEA.
    const auto check_function = [&info, &target](
                                    const krdbg::FunctionInfo& function,
                                    const std::vector<std::string>& direct_expected,
                                    const std::vector<std::string>& lea_expected) {
        std::vector<std::pair<std::int64_t, std::string>> variables;
        for (const krdbg::VariableInfo& variable : info.variables) {
            if (variable.function == function.identity() &&
                variable.location.kind == krdbg::LocationKind::FrameOffset) {
                variables.emplace_back(variable.location.frame_offset, variable.name);
            }
        }
        const auto variable_for = [&variables](std::int64_t offset) {
            for (const auto& [frame_offset, name] : variables) {
                if (frame_offset == offset) {
                    return name;
                }
            }
            return std::string{};
        };
        std::vector<std::string> direct;
        std::vector<std::string> lea;
        for (std::uint64_t address = function.begin; address < function.end;) {
            krdbg::InstructionView view;
            if (!target.disassemble(address, view) || view.length == 0) {
                break;
            }
            if (view.has_frame_offset) {
                const std::string expected = variable_for(view.frame_offset);
                const std::string label = krdbg::instruction_comment(info, view);
                if (expected.empty()) {
                    // A compiler temporary in the frame stays unlabelled.
                    CHECK(label.empty());
                } else {
                    CHECK_EQ(label, expected);
                    (view.mnemonic == "lea" ? lea : direct).push_back(label);
                }
            }
            address += view.length;
        }
        const auto contains = [](const std::vector<std::string>& names,
                                 const std::string& wanted) {
            return std::find(names.begin(), names.end(), wanted) != names.end();
        };
        for (const std::string& name : direct_expected) {
            CHECK(contains(direct, name));
        }
        for (const std::string& name : lea_expected) {
            CHECK(contains(lea, name));
        }
    };

    // -O1 keeps every named local in a frame slot, but folds the addresses:
    // `base`/`value` are stored directly, `first`/`second` also through their byte
    // forms, and the two reads take the local's address with one LEA.
    check_function(*user_main, {"base", "value", "first", "second"},
                   {"first", "second"});
    // The store-only SSA locals coalesce onto their value's slot, so `sum` is a
    // direct store rather than the copy store's LEA. `extra` and `status` are the
    // same shape in outer; `status` is never read, so its call-result home is the
    // variable's only storage.
    check_function(*add, {"a", "b", "sum"}, {});
    check_function(*outer, {"start", "extra", "status"}, {});

    // A compact `LEA Rd,[FP+d8]` is a frame address operand too; inside add it
    // names the same slot as the recorded `sum` local (-2 from the frame top).
    const std::uint8_t fp_lea[] = {0xCE, 0x4D, 0xFE};  // lea r4, [fp-0x2]
    CHECK(target.write_memory(add->end - 3, fp_lea));
    krdbg::InstructionView view;
    CHECK(target.disassemble(add->end - 3, view));
    CHECK_EQ(view.mnemonic, std::string("lea"));
    CHECK_EQ(view.operands, std::string("r4, [fp-0x2]"));
    CHECK(view.has_frame_offset);
    CHECK_EQ(view.frame_offset, std::int64_t{-2});
    CHECK_EQ(krdbg::instruction_comment(info, view), std::string("sum"));
}

// The compiler's wrapper main and user main share the display name `main`, but
// the producer now gives each a distinct resolution identity: the wrapper keeps
// the external symbol `main`, and the user main uses its symbol
// `__krc_user_main` because its display name differs from the symbol. A slot the
// wrapper addresses must not borrow the user main's record, so the wrapper's
// frame operands stay unlabelled while the user main labels its own. An address
// outside every debug function is stripped: it has no frame size to map, so its
// frame operands stay unlabelled too.
KRDBG_TEST(kr216_adapter_distinguishes_wrapper_and_user_main) {
    Loaded loaded = load("session_o1.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr ||
        !loaded.program.info.has_value()) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const krdbg::DebugInfo& info = *loaded.program.info;

    // The larger-frame main owns the variable records; the wrapper's frame is too
    // small to hold base/value/first, so the record set belongs to the user main.
    const krdbg::FunctionInfo* user_main = nullptr;
    const krdbg::FunctionInfo* wrapper = nullptr;
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.name != "main") {
            continue;
        }
        if (user_main == nullptr || function.frame > user_main->frame) {
            wrapper = user_main;
            user_main = &function;
        } else {
            wrapper = &function;
        }
    }
    CHECK(user_main != nullptr);
    CHECK(wrapper != nullptr);
    if (user_main == nullptr || wrapper == nullptr) {
        return;
    }
    // The two display rows are distinguishable by identity, which is what the
    // linker filters and session variable joins use.
    CHECK(user_main->identity() != wrapper->identity());
    CHECK_EQ(user_main->identity(), std::string("__krc_user_main"));
    CHECK_EQ(wrapper->identity(), std::string("main"));

    // The wrapper stores its result in the slot the user main's `second` record
    // names (-2); borrowing that record would label the wrong function's variable.
    // The wrapper's identity is now unique, so its frame operands get a frame
    // offset, but no variable record names identity `main`: the label stays empty.
    bool saw_wrapper_slot = false;
    for (std::uint64_t address = wrapper->begin; address < wrapper->end;) {
        krdbg::InstructionView view;
        if (!target.disassemble(address, view) || view.length == 0) {
            break;
        }
        if (view.operands.find("[sp+") != std::string::npos) {
            saw_wrapper_slot = true;
            CHECK(view.has_frame_offset);
            CHECK(krdbg::instruction_comment(info, view).empty());
        }
        address += view.length;
    }
    CHECK(saw_wrapper_slot);

    // The owner still labels its own slot: the user main's `second` operand names
    // the variable instead of losing it to the shared identity.
    std::int64_t second = 0;
    CHECK(variable_frame_offset(info, user_main->identity(), "second", second));
    bool saw_owner_slot = false;
    for (std::uint64_t address = user_main->begin; address < user_main->end;) {
        krdbg::InstructionView view;
        if (!target.disassemble(address, view) || view.length == 0) {
            break;
        }
        if (view.has_frame_offset && view.frame_offset == second) {
            saw_owner_slot = true;
            CHECK_EQ(krdbg::instruction_comment(info, view), std::string("second"));
        }
        address += view.length;
    }
    CHECK(saw_owner_slot);

    // An address after every debug function is stripped. Its `LEA Rd,[SP+d16]` and
    // direct `LD Rd,[SP+d]` are frame accesses the machine executes, but no
    // function gives the frame size to map them, so the view carries neither a
    // frame offset nor a label.
    std::uint64_t stripped = 0;
    for (const krdbg::FunctionInfo& function : info.functions) {
        stripped = std::max(stripped, function.end);
    }
    CHECK(stripped != 0);
    const std::uint8_t lea[] = {0xF1, 0x44, 0x10, 0x00};  // lea r4, [sp+0x10]
    const std::uint8_t load[] = {0xC0, 0x4F, 0x10};       // ld r4, [sp+0x10]
    CHECK(target.write_memory(stripped, lea));
    krdbg::InstructionView view;
    CHECK(target.disassemble(stripped, view));
    CHECK_EQ(view.mnemonic, std::string("lea"));
    CHECK(view.operands.find("sp+0x10") != std::string::npos);
    CHECK(!view.has_frame_offset);
    CHECK(krdbg::instruction_comment(info, view).empty());
    CHECK(target.write_memory(stripped + 4, load));
    CHECK(target.disassemble(stripped + 4, view));
    CHECK_EQ(view.mnemonic, std::string("ld"));
    CHECK(view.operands.find("sp+0x10") != std::string::npos);
    CHECK(!view.has_frame_offset);
    CHECK(krdbg::instruction_comment(info, view).empty());
}

// A debugger range is all-or-nothing and respects the machine's two faulting
// windows: the null page and the reserved window. The last byte before the
// reserved window is addressable, and one byte past the 64 KiB space is not.
KRDBG_TEST(kr216_adapter_memory_bounds) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;

    const std::uint8_t bytes[4] = {0x11, 0x22, 0x33, 0x44};
    CHECK(target.write_memory(0x400, bytes));
    std::uint8_t read_back[4] = {};
    CHECK(target.read_memory(0x400, read_back));
    for (int index = 0; index < 4; ++index) {
        CHECK_EQ(read_back[index], bytes[index]);
    }

    // The null page faults on every access, so a range touching it is refused
    // whole; the first address above it is ordinary RAM.
    CHECK(!target.write_memory(0x00, std::span<const std::uint8_t>(bytes, 1)));
    CHECK(!target.read_memory(0x00, std::span<std::uint8_t>(read_back, 1)));
    CHECK(!target.write_memory(0xFF, std::span<const std::uint8_t>(bytes, 1)));
    CHECK(!target.read_memory(0x00FE, std::span<std::uint8_t>(read_back, 2)));
    CHECK(target.write_memory(0x100, std::span<const std::uint8_t>(bytes, 1)));
    CHECK(target.read_memory(0x100, std::span<std::uint8_t>(read_back, 1)));

    // The reserved window above the I/O range faults too, so the last valid
    // address is 0xFF7F; a range that crosses into the window is refused.
    CHECK(target.write_memory(0xFF7F, std::span<const std::uint8_t>(bytes, 1)));
    CHECK(target.read_memory(0xFF7F, std::span<std::uint8_t>(read_back, 1)));
    CHECK_EQ(read_back[0], 0x11U);
    CHECK(!target.write_memory(0xFF7F, std::span<const std::uint8_t>(bytes, 2)));
    CHECK(!target.read_memory(0xFF7F, std::span<std::uint8_t>(read_back, 2)));
    CHECK(!target.write_memory(0xFF80, std::span<const std::uint8_t>(bytes, 1)));
    CHECK(!target.read_memory(0xFFFF, std::span<std::uint8_t>(read_back, 1)));
    CHECK(!target.write_memory(0x10000ULL,
                               std::span<const std::uint8_t>(bytes, 1)));
    CHECK(!target.read_memory(0x10000ULL, std::span<std::uint8_t>(read_back, 1)));
}

KRDBG_TEST(kr216_adapter_refuses_bad_images) {
    // A file that is not a K216 container is refused with the parser's reason.
    TempFile garbage("krdbg-kr216-garbage.kr216", "NOTACONTAINER");
    krdbg::kr216adapter::LoadedProgram rejected;
    std::string error;
    CHECK(!krdbg::kr216adapter::load_image(garbage.path(), options(), rejected,
                                           error));
    CHECK(!error.empty());

    // An empty file is not an image either.
    TempFile empty("krdbg-kr216-empty.kr216", "");
    rejected = {};
    error.clear();
    CHECK(!krdbg::kr216adapter::load_image(empty.path(), options(), rejected,
                                           error));
    CHECK(!error.empty());

    // A missing file names the path it could not open.
    rejected = {};
    error.clear();
    CHECK(!krdbg::kr216adapter::load_image(
        (std::filesystem::temp_directory_path() / "krdbg-kr216-missing.kr216")
            .string(),
        options(), rejected, error));
    CHECK(!error.empty());
}

// The smoke the CTest row krdbg_kr216_app_smoke runs: an adapter-enabled build
// loads a committed container, names the program's source, and one instruction
// step retires and moves the PC.
KRDBG_TEST(kr216_app_smoke_loads_and_steps) {
    Loaded loaded = load("session.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    const krdbg::TargetLayout& layout = loaded.program.target->layout(0);
    CHECK_EQ(layout.name, std::string("KR216"));
    CHECK(layout.has_com_port);
    CHECK(!layout.has_framebuffer);

    CHECK(loaded.program.debug_path == krdbg::kr216adapter::DebugPath::Kdbg);
    CHECK(loaded.program.info.has_value());
    if (loaded.program.info.has_value()) {
        bool saw_program_source = false;
        for (const krdbg::SourceFile& source : loaded.program.info->sources) {
            if (source.path.find("symbols_c.c") != std::string::npos) {
                saw_program_source = true;
            }
        }
        CHECK(saw_program_source);
        CHECK(!loaded.program.info->lines.empty());
    }

    const std::uint64_t before = loaded.program.target->pc();
    CHECK(before != 0U);
    const krdbg::StopResult stepped =
        loaded.program.target->step_instruction();
    CHECK(stepped.kind == krdbg::StopKind::Retired);
    CHECK(loaded.program.target->pc() != before);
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

} // namespace

// Memory-usage phase 2: the loaded image's sections become code/rodata/data/BSS
// spans carrying the bytes the loader placed, and the machine's stack and I/O
// windows follow them. The values are session.kr216's own section table: code
// runs from the reset vector at 0x0100 to the end of the last .text section at
// 0x0469, with 0x0268 bytes of sections inside that 0x0369-byte range.
KRDBG_TEST(kr216_adapter_reports_memory_spans_from_the_loaded_image) {
    Loaded loaded = load("session.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    const std::vector<krdbg::MemorySpan> spans = target.memory_usage();
    CHECK_EQ(spans.size(), 6U);

    const krdbg::MemorySpan* code = find_span(spans, "code");
    CHECK(code != nullptr);
    if (code != nullptr) {
        CHECK(code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(code->base, 0x0100U);
        CHECK_EQ(code->reserved, 0x0369U);
        CHECK_EQ(code->used, 0x0268U);
        CHECK(code->used_known);
    }

    const krdbg::MemorySpan* rodata = find_span(spans, "rodata");
    CHECK(rodata != nullptr);
    if (rodata != nullptr) {
        CHECK(rodata->role == krdbg::MemoryRole::Data);
        CHECK_EQ(rodata->base, 0x046AU);
        CHECK_EQ(rodata->reserved, 4U);
        CHECK_EQ(rodata->used, 4U);
        CHECK(rodata->used_known);
    }

    const krdbg::MemorySpan* data = find_span(spans, "data");
    CHECK(data != nullptr);
    if (data != nullptr) {
        CHECK_EQ(data->role, krdbg::MemoryRole::Data);
        CHECK_EQ(data->base, 0x046EU);
        CHECK_EQ(data->reserved, 2U);
        CHECK_EQ(data->used, 2U);
        CHECK(data->used_known);
    }

    const krdbg::MemorySpan* bss = find_span(spans, "bss");
    CHECK(bss != nullptr);
    if (bss != nullptr) {
        CHECK_EQ(bss->role, krdbg::MemoryRole::Data);
        CHECK_EQ(bss->base, 0x0470U);
        CHECK_EQ(bss->reserved, 4U);
        CHECK_EQ(bss->used, 4U);
        CHECK(bss->used_known);
    }

    // The stack window is the machine's, and a freshly loaded image has the
    // reset SP at its top: an empty stack, not an unmeasured one.
    const krdbg::StackUsage usage = target.stack_usage();
    CHECK(usage.known());
    CHECK_EQ(usage.base, 0x0100U);
    CHECK_EQ(usage.top, 0xFEF0U);
    CHECK_EQ(usage.current, 0U);
    CHECK(!usage.peak_known);  // kr216 tracks no stack high-water mark
    const krdbg::MemorySpan* stack = find_span(spans, "stack");
    CHECK(stack != nullptr);
    if (stack != nullptr) {
        CHECK(stack->role == krdbg::MemoryRole::Stack);
        CHECK_EQ(stack->base, 0x0100U);
        CHECK_EQ(stack->reserved, 0xFDF0U);
        CHECK_EQ(stack->used, 0U);
        CHECK(stack->used_known);
    }

    // The I/O window is addressed memory, not program memory: no used count.
    const krdbg::MemorySpan* mmio = find_span(spans, "mmio");
    CHECK(mmio != nullptr);
    if (mmio != nullptr) {
        CHECK(mmio->role == krdbg::MemoryRole::Other);
        CHECK_EQ(mmio->base, 0xFF00U);
        CHECK_EQ(mmio->reserved, 0x0080U);
        CHECK(!mmio->used_known);
    }
}

// The occupancy is measured from the selected context's SP, and a SP outside the
// stack window is unknown rather than an empty stack.
KRDBG_TEST(kr216_adapter_stack_usage_follows_sp) {
    Loaded loaded = load("session.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *loaded.program.target;
    krdbg::ScalarValue sp;
    sp.bits = 0xFE00;
    sp.width = 16;
    CHECK(target.write_value("core", 1, sp));
    const krdbg::StackUsage usage = target.stack_usage();
    CHECK(usage.known());
    CHECK_EQ(usage.current, 0x00F0U);
    const std::vector<krdbg::MemorySpan> spans = target.memory_usage();
    const krdbg::MemorySpan* stack = find_span(spans, "stack");
    CHECK(stack != nullptr);
    if (stack != nullptr) {
        CHECK_EQ(stack->used, 0x00F0U);
        CHECK(stack->used_known);
    }

    sp.bits = 0x0008;  // inside the null page: outside every stack window
    CHECK(target.write_value("core", 1, sp));
    CHECK(!target.stack_usage().known());
    const std::vector<krdbg::MemorySpan> outside = target.memory_usage();
    const krdbg::MemorySpan* unknown = find_span(outside, "stack");
    CHECK(unknown != nullptr);
    if (unknown != nullptr) {
        CHECK(!unknown->used_known);
    }
}

// Cross-adapter parity: the kr32, kr216 and kr232 suites run the same scripted
// display/input transcript from adapter_display_parity.h and compare it to one
// shared expected value. The adapters serve the common krcm terminal through the
// shared krdbg::GuestTextDisplay, so a per-VM copy of the wrapper shows up here.
KRDBG_TEST(kr216_adapter_display_parity_with_the_family) {
    Loaded loaded = load("loaded.kr216");
    CHECK(loaded.ok);
    if (!loaded.ok || loaded.program.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = loaded.program.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }
    CHECK_DISPLAY_PARITY(*display);
}
