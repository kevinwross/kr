#include "test_framework.h"

#include "adapter_display_parity.h"
#include "build_chain.h"
#include "kr32_adapter.h"

#include "test_scene.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "krdbg/disassembly.h"
#include "krdbg/session.h"
#include "krdbg/surface.h"

namespace {

// The fixture records its source path relative to the checkout root, and the
// debugger's default source root is that checkout root, so a test resolves it
// the way the demo does by default. KRDBG_SOURCE_ROOT names the debugger
// component directory.
std::string repository_root() {
    return std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path().string();
}

krdbg::kr32adapter::Options fixture_options() {
    krdbg::kr32adapter::Options options;
    options.source_roots = {repository_root()};
    return options;
}

std::string environment_value(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::string result(value);
        std::free(value);
        return result;
    }
    return {};
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
#endif
}

std::string source_path(const krdbg::DebugInfo& info) {
    CHECK(!info.sources.empty());
    return info.sources.empty() ? std::string{} : info.sources.front().path;
}

const krdbg::VariableView* find_variable(
    const std::vector<krdbg::VariableView>& variables, std::string_view name) {
    for (const krdbg::VariableView& variable : variables) {
        if (variable.name == name) {
            return &variable;
        }
    }
    return nullptr;
}

std::vector<std::string> disassembly_comments(
    const krdbg::DebugInfo& info, krdbg::IDebugTarget& target,
    const krdbg::FunctionInfo& function) {
    std::vector<std::string> comments;
    for (std::uint64_t address = function.begin; address < function.end;) {
        krdbg::InstructionView view;
        if (!target.disassemble(address, view) || view.length == 0) {
            break;
        }
        comments.push_back(krdbg::instruction_comment(info, view));
        address += view.length;
    }
    return comments;
}

bool contains_comment(const std::vector<std::string>& comments,
                      std::string_view expected) {
    return std::find(comments.begin(), comments.end(), expected) !=
           comments.end();
}

// The DISPLAY grid as text, one line per row, with non-printable cells as spaces.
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
            text.push_back(code >= 32 && code < 127
                               ? static_cast<char>(code)
                               : ' ');
        }
        text.push_back('\n');
    }
    return text;
}

} // namespace

KRDBG_TEST(kr32_adapter_loads_the_kdbg_fixture) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    CHECK(program.info.has_value());
    const krdbg::DebugInfo& info = *program.info;
    CHECK(!info.sources.empty());
    CHECK(!info.functions.empty());
    CHECK(std::filesystem::exists(source_path(info)));
    CHECK_EQ(program.target->layout(1).address_bits, 32U);
    // KR32 instructions can be 8 bytes; the surface advances by the decoded
    // length, otherwise extension words appear as instructions.
    CHECK_EQ(program.target->layout(1).instruction_alignment, 4U);
    CHECK(program.target->layout(1).variable_instruction_length);
    CHECK_EQ(program.target->contexts().size(), 1U);
    CHECK(program.target->com_port() != nullptr);
    CHECK(program.target->video() == nullptr);

    bool saw_global = false;
    for (const krdbg::VariableInfo& variable : info.variables) {
        if (variable.name == "global_counter" &&
            (variable.flags & krdbg::VariableGlobal) != 0) {
            saw_global = true;
            CHECK_EQ(variable.size, 4U);
        }
    }
    CHECK(saw_global);
}

KRDBG_TEST(kr32_adapter_exposes_the_tile_as_a_4x4_matrix) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::TargetLayout& layout = program.target->layout(1);
    const krdbg::RegisterGroup* tile = nullptr;
    for (const krdbg::RegisterGroup& group : layout.groups) {
        if (group.id == "tile") {
            tile = &group;
            break;
        }
    }
    CHECK(tile != nullptr);
    if (tile != nullptr) {
        CHECK(tile->kind == krdbg::GroupKind::Matrix);
        CHECK_EQ(tile->matrix_rows, 4);
        CHECK_EQ(tile->matrix_columns, 4);
    }
    float value = 0.0F;
    CHECK(program.target->read_matrix("tile", 0, 0, value));
    CHECK(program.target->write_matrix("tile", 3, 3, 1.5F));
    CHECK(program.target->read_matrix("tile", 3, 3, value));
    CHECK(value == 1.5F);
    // Outside the 4x4 tile the group reports no value rather than reading the
    // next tile's storage.
    CHECK(!program.target->read_matrix("tile", 4, 0, value));
    CHECK(!program.target->read_matrix("tile", 0, 4, value));
}
// R7 (GPR index 7) is the family frame pointer: it stays in REGISTERS with the
// Fp role and the FP label, and CORE does not repeat the same value as a second
// FP row. The CORE order is pinned so read_value, write_value and the layout
// cannot drift apart.
KRDBG_TEST(kr32_layout_marks_r7_as_fp_without_a_duplicate_core_row) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *program.target;
    const krdbg::TargetLayout& layout = target.layout(1);

    const krdbg::RegisterGroup* gpr = nullptr;
    const krdbg::RegisterGroup* core = nullptr;
    for (const krdbg::RegisterGroup& group : layout.groups) {
        if (group.id == "gpr") {
            gpr = &group;
        } else if (group.id == "core") {
            core = &group;
        }
    }
    CHECK(gpr != nullptr);
    CHECK(core != nullptr);
    if (gpr != nullptr) {
        CHECK_EQ(gpr->registers.size(), 16U);
        int frame_pointers = 0;
        for (const krdbg::RegisterDef& definition : gpr->registers) {
            if (definition.role == krdbg::RegisterRole::Fp) {
                ++frame_pointers;
            }
        }
        CHECK_EQ(frame_pointers, 1);
        CHECK_EQ(gpr->registers[7].id, std::string("r7"));
        CHECK_EQ(gpr->registers[7].label, std::string("FP"));
        CHECK(gpr->registers[7].role == krdbg::RegisterRole::Fp);
    }
    if (core != nullptr) {
        // pc, sp, ticks, tsp, mctl, ptbr, far: the FP alias is gone and no
        // CORE row carries the frame-pointer role.
        const char* ids[] = {"pc", "sp", "ticks", "tsp", "mctl", "ptbr", "far"};
        CHECK_EQ(core->registers.size(), 7U);
        for (std::size_t index = 0;
             index < core->registers.size() && index < 7U; ++index) {
            CHECK_EQ(core->registers[index].id, std::string(ids[index]));
            CHECK(core->registers[index].role != krdbg::RegisterRole::Fp);
        }
        // Index 2 is TICKS (64-bit, read-only) now, not a 32-bit FP alias.
        krdbg::ScalarValue value;
        CHECK(target.read_value("core", 2, value));
        CHECK_EQ(value.width, 64U);
        CHECK_EQ(value.bits, target.instructions_executed());
        CHECK(!target.write_value("core", 2, krdbg::ScalarValue{0x1234, 64}));
        // Index 6 is FAR (read-only in the layout) and index 7 no longer
        // exists, so the removed FP alias cannot be addressed as a CORE value.
        CHECK(!core->registers[6].writable);
        CHECK(!target.read_value("core", 7, value));
        CHECK(!target.write_value("core", 7, krdbg::ScalarValue{0x1234, 32}));
        // TSP stays a writable 32-bit value after the index shift.
        CHECK(target.write_value("core", 3,
                                 krdbg::ScalarValue{0xA5A5A5A5U, 32}));
        CHECK(target.read_value("core", 3, value));
        CHECK_EQ(value.bits, std::uint64_t{0xA5A5A5A5U});
        CHECK(target.write_value("core", 3, krdbg::ScalarValue{0, 32}));
        // CORE's MCTL/PTBR/FAR rows still read the same control registers as
        // the CONTROL group after the renumbering.
        krdbg::ScalarValue core_value;
        krdbg::ScalarValue control_value;
        const int core_indices[] = {4, 5, 6};
        const int control_indices[] = {2, 3, 4};
        for (int slot = 0; slot < 3; ++slot) {
            CHECK(target.read_value("core", core_indices[slot], core_value));
            CHECK(target.read_value("control", control_indices[slot],
                                    control_value));
            CHECK_EQ(core_value.bits, control_value.bits);
        }
    }

    // R7 is still the writable GPR frame pointer; writing it must not change
    // any CORE row, because CORE no longer aliases it.
    krdbg::ScalarValue before;
    CHECK(target.read_value("gpr", 7, before));
    const std::uint64_t sentinel = 0x13579BDFU;
    CHECK(target.write_value("gpr", 7, krdbg::ScalarValue{sentinel, 32}));
    krdbg::ScalarValue after;
    CHECK(target.read_value("gpr", 7, after));
    CHECK_EQ(after.bits, sentinel);
    for (int index = 0; index < 7; ++index) {
        krdbg::ScalarValue value;
        CHECK(target.read_value("core", index, value));
        CHECK(value.bits != sentinel);
    }
    CHECK(target.write_value("gpr", 7, before));
}

KRDBG_TEST(kr32_adapter_breakpoint_step_locals_stack_and_globals) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::IDebugTarget* raw = target.get();
    krdbg::DebugSession session(std::move(target), info,
                               std::function<bool(krdbg::IDebugTarget&,
                                                  std::string&)>{});
    const std::string source = source_path(info);

    const krdbg::StopResult at_point =
        session.run_to_line(source, 22);
    CHECK(at_point.kind == krdbg::StopKind::Retired);
    const krdbg::LineInfo* line = session.line_at(session.pc());
    CHECK(line != nullptr);
    CHECK_EQ(line->line, 22U);

    const krdbg::StopResult at_call = session.run_to_line(source, 24);
    CHECK(at_call.kind == krdbg::StopKind::Retired);
    line = session.line_at(session.pc());
    CHECK(line != nullptr);
    CHECK_EQ(line->line, 24U);

    const std::vector<krdbg::VariableView> locals = session.locals(0);
    const krdbg::VariableView* point = find_variable(locals, "point");
    CHECK(point != nullptr);
    if (point != nullptr) {
        const std::vector<krdbg::MemberView> members = session.members(*point);
        CHECK(members.size() >= 2U);
        bool saw_x = false;
        bool saw_y = false;
        for (const krdbg::MemberView& member : members) {
            if (member.name == "x") {
                saw_x = true;
                CHECK_EQ(member.value, "3");
            }
            if (member.name == "y") {
                saw_y = true;
                CHECK_EQ(member.value, "4");
            }
        }
        CHECK(saw_x);
        CHECK(saw_y);
    }
    const std::vector<krdbg::VariableView> globals = session.globals();
    const krdbg::VariableView* counter = find_variable(globals, "global_counter");
    CHECK(counter != nullptr);
    if (counter != nullptr) {
        CHECK_EQ(counter->value, "7");
    }

    const krdbg::StopResult in_add = session.step(krdbg::StepMode::LineIn);
    CHECK(in_add.kind == krdbg::StopKind::Retired);
    line = session.line_at(session.pc());
    CHECK(line != nullptr);
    // The producer records `add`'s definition line at its entry instruction, so
    // LineIn stops there before the prologue has built the frame. Cross the
    // prologue to the body's first line, where unwinding finds the caller.
    CHECK_EQ(line->line, 13U);
    const krdbg::StopResult in_body = session.run_to_line(source, 14);
    CHECK(in_body.kind == krdbg::StopKind::Retired);
    line = session.line_at(session.pc());
    CHECK(line != nullptr);
    CHECK_EQ(line->line, 14U);
    const std::vector<krdbg::FrameView> frames = session.call_stack();
    CHECK(frames.size() >= 2U);
    CHECK_EQ(frames.front().function, "add");
    CHECK_EQ(frames[1].function, "main");
    const std::vector<krdbg::VariableView> caller_locals = session.locals(1);
    CHECK(find_variable(caller_locals, "point") != nullptr);

    const krdbg::StopResult back = session.step(krdbg::StepMode::LineOut);
    CHECK(back.kind == krdbg::StopKind::Retired);
    line = session.line_at(session.pc());
    CHECK(line != nullptr);
    CHECK(line->line == 24U || line->line == 25U);

    const krdbg::StopResult at_global = session.run_to_line(source, 25);
    CHECK(at_global.kind == krdbg::StopKind::Retired);
    const krdbg::StopResult after_global = session.step(krdbg::StepMode::LineOver);
    CHECK(after_global.kind == krdbg::StopKind::Retired);
    const std::vector<krdbg::VariableView> updated = session.globals();
    const krdbg::VariableView* updated_counter =
        find_variable(updated, "global_counter");
    CHECK(updated_counter != nullptr);
    if (updated_counter != nullptr) {
        CHECK_EQ(updated_counter->value, "14");
    }

    const krdbg::StopResult at_input = session.run_to_line(source, 31);
    CHECK(at_input.kind == krdbg::StopKind::Retired);
    CHECK_EQ(raw->com_port()->status().rx_ready, false);
    CHECK(raw->com_port()->write_input('A'));
    // Family stdio is the DISPLAY terminal page; the debug serial COM page does
    // not carry putchar/printf output.
    krdbg::ITextDisplay* display = raw->text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        const std::string screen = display_text(display);
        CHECK(screen.find("KR32") != std::string::npos);
    }
    const std::string output = [&raw] {
        std::string text;
        std::uint8_t byte = 0;
        while (raw->com_port()->read_output(byte)) {
            text.push_back(static_cast<char>(byte));
        }
        return text;
    }();
    CHECK_EQ(output, std::string());
    const krdbg::StopResult at_return = session.run_to_line(source, 32);
    CHECK(at_return.kind == krdbg::StopKind::Retired);
    const krdbg::LineInfo* input_line = session.line_at(session.pc());
    CHECK(input_line != nullptr);
    CHECK_EQ(input_line->line, 32U);
    const std::vector<krdbg::VariableView> input_locals = session.locals(0);
    const krdbg::VariableView* input = find_variable(input_locals, "input");
    CHECK(input != nullptr);
    if (input != nullptr) {
        CHECK_EQ(input->value, "65");
    }
}

KRDBG_TEST(kr32_adapter_memory_disassembly_and_unwind) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::IDebugTarget* raw = target.get();
    krdbg::DebugSession session(std::move(target), info,
                               std::function<bool(krdbg::IDebugTarget&,
                                                  std::string&)>{});
    const std::string source = source_path(info);
    CHECK(session.run_to_line(source, 14).kind == krdbg::StopKind::Retired);

    std::array<std::uint8_t, 4> bytes{};
    CHECK(raw->read_memory(0x10000, bytes));
    krdbg::InstructionView instruction;
    CHECK(raw->disassemble(0x10000, instruction));
    // KR32 emits each function in its own `.text.<symbol>` section, so the
    // hand-written startup `.text` comes first; 0x10000 is `_start`, whose
    // first instruction is the two-word `LEA R1, [__stack_limit]`.
    CHECK_EQ(instruction.length, 8U);
    CHECK(!instruction.mnemonic.empty());
    krdbg::InstructionView startup;
    CHECK(raw->disassemble(0x10214, startup));
    CHECK(startup.length >= 4U);
    CHECK(startup.mnemonic != ".word");

    // The shared disassembly resolver needs structured operands from the
    // adapter, not only rendered text. Scan the fixture's functions for a
    // base-R7 frame access whose slot the debug payload can name.
    bool labelled_frame_slot = false;
    for (const krdbg::FunctionInfo& function : info.functions) {
        for (std::uint64_t at = function.begin; at < function.end;) {
            krdbg::InstructionView view;
            if (!raw->disassemble(at, view) || view.length == 0) break;
            if (view.has_frame_offset &&
                !krdbg::instruction_comment(info, view).empty()) {
                labelled_frame_slot = true;
                break;
            }
            at += view.length;
        }
        if (labelled_frame_slot) break;
    }
    CHECK(labelled_frame_slot);

    const std::vector<krdbg::RawFrame> frames = raw->unwind();
    CHECK(frames.size() >= 2U);
    CHECK_EQ(frames.front().pc, session.pc());
    CHECK(frames[1].pc > 0U);
}

KRDBG_TEST(kr32_adapter_reload_preserves_the_line_breakpoint) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::DebugSession session(std::move(target), info,
                               std::function<bool(krdbg::IDebugTarget&,
                                                  std::string&)>{});
    const std::string source = source_path(info);
    session.add_line_breakpoint(source, 24);
    CHECK_EQ(session.breakpoints().size(), 1U);
    std::string restart_error;
    CHECK(session.restart(restart_error));
    CHECK_EQ(session.breakpoints().size(), 1U);
    CHECK(session.breakpoints()[0].has_line);
    CHECK(session.run_to_line(source, 22).kind == krdbg::StopKind::Retired);
}

KRDBG_TEST(kr32_adapter_line_over_skips_the_call) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::DebugSession session(std::move(target), info,
                               std::function<bool(krdbg::IDebugTarget&,
                                                  std::string&)>{});
    const std::string source = source_path(info);
    CHECK(session.run_to_line(source, 24).kind == krdbg::StopKind::Retired);
    const krdbg::StopResult over = session.step(krdbg::StepMode::LineOver);
    CHECK(over.kind == krdbg::StopKind::Retired);
    const krdbg::LineInfo* line = session.line_at(session.pc());
    CHECK(line != nullptr);
    CHECK_EQ(line->line, 25U);
    CHECK_EQ(session.call_stack().size(), 1U);
}

KRDBG_TEST(kr32_ui_loaded_state_matches_the_committed_golden) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::DebugSession session(
        std::move(target), info,
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{},
        [] { return std::chrono::steady_clock::time_point{}; });
    const krdbg::DebugInfo& loaded_info = session.info();
    for (std::size_t index = 0; index < loaded_info.functions.size(); ++index) {
        if (loaded_info.functions[index].name != "main") {
            continue;
        }
        std::uint64_t first_line = 0;
        for (const krdbg::LineInfo& line : loaded_info.lines) {
            if (line.function == index &&
                (first_line == 0 || line.address < first_line)) {
                first_line = line.address;
            }
        }
        if (first_line != 0) {
            session.run_to_address(first_line);
        }
        break;
    }

    krdbg::test::FakeHost host;
    krdbg::DebuggerSurface surface(session, host);
    surface.resize(1440, 900);
    surface.set_program_info(krdbg::ProgramInfo{
        KRDBG_KR32_FIXTURE,
        std::filesystem::path(KRDBG_KR32_FIXTURE).filename().string(),
        session.pc(), true});
    krdbg::Canvas canvas(surface.width(), surface.height());
    surface.render(canvas);
    char hash[24] = {};
    std::snprintf(hash, sizeof(hash), "%016llX",
                  static_cast<unsigned long long>(canvas.hash()));
#if defined(__linux__)
    const std::string path =
        std::string(KRDBG_GOLDEN_DIR) + "/kr32-loaded-linux.hash";
#else
    const std::string path =
        std::string(KRDBG_GOLDEN_DIR) + "/kr32-loaded.hash";
#endif
    if (krdbg::test::update_goldens()) {
        krdbg::test::write_golden(path, hash);
        return;
    }
    std::ifstream input(path);
    std::string expected;
    std::getline(input, expected);
    CHECK_EQ(std::string(hash), expected);
}
KRDBG_TEST(kr32_adapter_reports_extended_instruction_lengths) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    const krdbg::TargetLayout& layout = target->layout(target->current_context());
    std::uint64_t writable = 0;
    for (const krdbg::MemoryRegion& region : layout.memory) {
        if (region.writable && region.size >= 8) {
            writable = region.base;
            break;
        }
    }
    CHECK(writable != 0U);
    // MOV R1, #0x00000400 is the two-word form: 0x00201c00 then the literal.
    const std::array<std::uint8_t, 8> extended{0x00, 0x1C, 0x20, 0x00,
                                               0x00, 0x04, 0x00, 0x00};
    CHECK(target->write_memory(writable, extended));
    krdbg::InstructionView instruction;
    CHECK(target->disassemble(writable, instruction));
    CHECK_EQ(instruction.length, 8U);
    CHECK(instruction.operands.find("0x00000400") != std::string::npos);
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

KRDBG_TEST(kr32_adapter_reports_memory_spans_from_the_loaded_image) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr) {
        return;
    }
    const std::vector<krdbg::MemorySpan> spans = program.target->memory_usage();
    CHECK_EQ(spans.size(), 5U);

    const krdbg::MemorySpan* code = find_span(spans, "code");
    CHECK(code != nullptr);
    if (code != nullptr) {
        CHECK(code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(code->base, 0x0001'0000U);
        CHECK_EQ(code->reserved, 0x026CU);
        CHECK_EQ(code->used, 0x026CU);
        CHECK(code->used_known);
    }

    const krdbg::MemorySpan* data = find_span(spans, "data");
    CHECK(data != nullptr);
    if (data != nullptr) {
        CHECK(data->role == krdbg::MemoryRole::Data);
        CHECK_EQ(data->base, 0x0001'026CU);
        CHECK_EQ(data->reserved, 0x2CU);  // .data 4 + .cpp_except 40
        CHECK_EQ(data->used, 0x2CU);
        CHECK(data->used_known);
    }

    // The stack grows down from the top of RAM (128 MiB in the default machine)
    // to the first RAM byte above the guard page, and setup_arguments has already
    // put the program's arguments on it.
    const krdbg::StackUsage usage = program.target->stack_usage();
    CHECK(usage.known());
    CHECK_EQ(usage.base, 0x0001'0000U);
    CHECK_EQ(usage.top, 0x0801'0000U);
    CHECK(usage.current > 0U);
    CHECK(!usage.peak_known);  // kr32 tracks no stack high-water mark
    const krdbg::MemorySpan* stack = find_span(spans, "stack");
    CHECK(stack != nullptr);
    if (stack != nullptr) {
        CHECK(stack->role == krdbg::MemoryRole::Stack);
        CHECK_EQ(stack->base, usage.base);
        CHECK_EQ(stack->reserved, usage.top - usage.base);
        CHECK_EQ(stack->used, usage.current);
        CHECK(stack->used_known);
    }

    // Device windows: addressed memory, not program memory.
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
        CHECK_EQ(mmio->base, 0xFFF0'0000U);
        CHECK_EQ(mmio->reserved, 0x000F'0000U);
        CHECK(!mmio->used_known);
    }
    // No heap exists outside the OS.
    CHECK(find_span(spans, "heap") == nullptr);
}

KRDBG_TEST(kr32_adapter_display_parity_with_the_family) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = program.target->text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }
    CHECK_DISPLAY_PARITY(*display);
}

// The fixture's local `Point` is addressed through a register (LEA), so its
// fields are constant member accesses rather than direct frame slots. The
// adapter's provenance names those fields without changing direct frame-slot
// labels; both come from the same debug payload.
KRDBG_TEST(kr32_adapter_decorates_struct_members_in_the_fixture) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr || !program.info.has_value()) {
        return;
    }
    const krdbg::DebugInfo& info = *program.info;
    const krdbg::FunctionInfo* main_function = nullptr;
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.name == "main") {
            main_function = &function;
            break;
        }
    }
    CHECK(main_function != nullptr);
    if (main_function == nullptr) {
        return;
    }
    const std::vector<std::string> comments =
        disassembly_comments(info, *program.target, *main_function);
    CHECK(contains_comment(comments, "point.x"));
    CHECK(contains_comment(comments, "point.y"));
}

// A real members.cpp image built through the host chain carries frame
// variables and struct types, and its runtime stubs overlap user functions
// (weak/strong F ranges), so this exercises the innermost-function choice and
// the member provenance together. Requires a toolchain prefix; skipped when
// KRDBG_KRC_PREFIX is unset, like the host-build tests.
KRDBG_TEST(kr32_adapter_decorates_members_source_when_toolchain_is_configured) {
    const std::string prefix = environment_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    krdbg::host::ToolchainPaths paths;
    std::string error;
    if (!krdbg::host::discover_toolchain(prefix, paths, error)) {
        CHECK(false);
        return;
    }
    krdbg::host::BuildChain chain(paths);
    const std::filesystem::path root = repository_root();
    krdbg::host::BuildOptions build;
    build.target = "kr32";
    build.source_root = root.string();
    const krdbg::host::BuildResult built =
        chain.build(root / "krc" / "examples" / "members.cpp", build);
    CHECK(built.ok);
    if (!built.ok) {
        std::fprintf(stderr, "members build failed: %s\n", built.error.c_str());
        return;
    }
    krdbg::kr32adapter::LoadedProgram program;
    krdbg::kr32adapter::Options options;
    options.source_roots = {root.string()};
    CHECK(krdbg::kr32adapter::load_standalone(built.image.string(), options,
                                              program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr || !program.info.has_value()) {
        return;
    }
    const krdbg::DebugInfo& info = *program.info;
    std::vector<std::string> comments;
    for (const krdbg::FunctionInfo& function : info.functions) {
        if (function.name.rfind("KRList", 0) != 0 &&
            function.name.rfind("KRAbsList", 0) != 0) {
            continue;
        }
        const std::vector<std::string> function_comments =
            disassembly_comments(info, *program.target, function);
        for (const std::string& comment : function_comments) {
            // An overlapping runtime range must not lend its name to a user
            // instruction's branch/call target.
            CHECK(comment.find("__krc_") == std::string::npos);
        }
        comments.insert(comments.end(), function_comments.begin(),
                        function_comments.end());
    }
    // Frame locals under the overlapping ranges.
    CHECK(contains_comment(comments, "this"));
    CHECK(contains_comment(comments, "value"));
    CHECK(contains_comment(comments, "node"));
    // Constant member accesses on frame-loaded pointers and address
    // temporaries, including one chain through a loaded pointer member.
    CHECK(contains_comment(comments, "node->value"));
    CHECK(contains_comment(comments, "node->prev"));
    CHECK(contains_comment(comments, "node->next"));
    CHECK(contains_comment(comments, "this->head_"));
    CHECK(contains_comment(comments, "this->tail_"));
    CHECK(contains_comment(comments, "this->count_"));
    CHECK(contains_comment(comments, "this->tail_->next"));
    CHECK(contains_comment(comments, "created->prev"));
    CHECK(contains_comment(comments, "created->next"));
    CHECK(contains_comment(comments, "this->node_"));
    CHECK(contains_comment(comments, "this->node_->value"));
}

// The user-facing shape: a real printf program under the KR32 adapter writes its
// output to the DISPLAY terminal page, exactly as the kr216 and kr232 adapters do,
// while the debug serial COM page stays empty.
KRDBG_TEST(kr32_adapter_display_stdio_matches_the_family) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_standalone(KRDBG_KR32_FIXTURE,
                                              fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr) {
        return;
    }
    krdbg::ITextDisplay* display = program.target->text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        krdbg::TextDisplayView before;
        CHECK(display->frame(before));
        CHECK_EQ(display_text(display).find("KR32"), std::string::npos);
    }
    const krdbg::StopResult stop = program.target->run(1'000'000);
    CHECK(stop.kind != krdbg::StopKind::Fault);
    if (display != nullptr) {
        const std::string screen = display_text(display);
        CHECK(screen.find("KR32") != std::string::npos);
    }
    std::uint8_t byte = 0;
    std::string serial;
    while (program.target->com_port() != nullptr &&
           program.target->com_port()->read_output(byte)) {
        serial.push_back(static_cast<char>(byte));
    }
    CHECK_EQ(serial, std::string());
}
