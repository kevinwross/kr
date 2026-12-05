#include "test_framework.h"

#include "adapter_display_parity.h"
#include "kr32_adapter.h"

#include "test_scene.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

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
    const std::string output = [&raw] {
        std::string text;
        std::uint8_t byte = 0;
        while (raw->com_port()->read_output(byte)) {
            text.push_back(static_cast<char>(byte));
        }
        return text;
    }();
    CHECK_EQ(output, std::string("KR32\n"));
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
    CHECK_EQ(instruction.length, 4U);
    CHECK(!instruction.mnemonic.empty());
    krdbg::InstructionView startup;
    CHECK(raw->disassemble(0x10214, startup));
    CHECK(startup.length >= 4U);
    CHECK(startup.mnemonic != ".word");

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

KRDBG_TEST(kr32_adapter_os_mode_loads_embedded_images_and_video) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_embedded_os(fixture_options(), program, error));
    CHECK(program.target != nullptr);
    CHECK(program.target->layout(1).has_framebuffer);
    CHECK(program.target->video() != nullptr);
    CHECK(program.target->com_port() != nullptr);
    // The embedded OS image carries KDBG in the current package; the adapter's
    // contract is to load the target and its devices, not to strip debug info.

    const krdbg::StopResult boot = program.target->run(2'000'000);
    (void)boot;
    CHECK(program.target->com_port()->write_input('A'));
    CHECK(program.target->com_port()->status().rx_ready);
    krdbg::FramebufferView frame;
    CHECK(program.target->video()->frame(frame));
    CHECK(frame.width > 0);
    CHECK(frame.height > 0);
    CHECK(!frame.pixels.empty());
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
KRDBG_TEST(kr32_adapter_timer_interrupts_do_not_stop_the_debugger) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_embedded_os(fixture_options(), program, error));
    const krdbg::DebugInfo info = *program.info;
    std::unique_ptr<krdbg::IDebugTarget> target = std::move(program.target);
    krdbg::DebugSession session(
        std::move(target), info,
        std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
    // The OS enables its 10,000-tick periodic timer before init. The first tick
    // is delivered as hardware IRQ vector 16, which the kernel handles; it must
    // not surface as a fault stop, or a run looks like a halted boot.
    const krdbg::StopResult result = session.run(500'000);
    CHECK(result.kind == krdbg::StopKind::Budget);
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

// Memory-usage phase 2: the loaded image's sections become code/data spans with
// the bytes the loader placed, and the machine's stack and device windows follow
// them. The values are m3.kr32's own section table: .text at 0x00010000 with
// 0x026C bytes, then .data and .cpp_except from 0x0001026C to 0x00010298.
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

// Under KR32OS the two loaded images are labelled, the kernel stack is the low
// 1 MiB window, a user process's stack is the guarded window near the top of the
// low 4 MiB, and the kernel's bump heap window is known but its occupancy is not.
KRDBG_TEST(kr32_adapter_os_memory_spans_label_images_and_windows) {
    krdbg::kr32adapter::LoadedProgram program;
    std::string error;
    CHECK(krdbg::kr32adapter::load_embedded_os(fixture_options(), program, error));
    CHECK(program.target != nullptr);
    if (program.target == nullptr) {
        return;
    }
    krdbg::IDebugTarget& target = *program.target;
    const std::vector<krdbg::MemorySpan> spans = target.memory_usage();
    CHECK_EQ(spans.size(), 7U);
    const krdbg::MemorySpan* kernel_code = find_span(spans, "kernel code");
    CHECK(kernel_code != nullptr);
    if (kernel_code != nullptr) {
        CHECK(kernel_code->role == krdbg::MemoryRole::Code);
        CHECK_EQ(kernel_code->base, 0x0002'0000U);
        CHECK(kernel_code->used_known);
        CHECK(kernel_code->used > 0U);
    }
    const krdbg::MemorySpan* kernel_data = find_span(spans, "kernel data");
    CHECK(kernel_data != nullptr);
    if (kernel_data != nullptr) {
        CHECK(kernel_data->role == krdbg::MemoryRole::Data);
        CHECK(kernel_data->used_known);
        CHECK(kernel_data->used > 0U);
    }
    const krdbg::MemorySpan* bios_code = find_span(spans, "bios code");
    CHECK(bios_code != nullptr);
    if (bios_code != nullptr) {
        CHECK_EQ(bios_code->role, krdbg::MemoryRole::Code);
        CHECK_EQ(bios_code->base, 0xFFFF'0000U);
        CHECK(bios_code->used_known);
    }

    // The kernel stack runs from the first page above the kernel image to the
    // OS's 1 MiB stack top. FP/SP in the trap-stack region is measured from it.
    krdbg::ScalarValue sp;
    sp.bits = 0x000D'FFF0U;
    sp.width = 32;
    CHECK(target.write_value("core", 1, sp));
    const krdbg::StackUsage kernel_stack = target.stack_usage();
    CHECK(kernel_stack.known());
    CHECK_EQ(kernel_stack.top, 0x0010'0000U);
    CHECK(kernel_stack.base >= 0x0002'0000U);
    CHECK_EQ(kernel_stack.base % 0x1000U, 0U);
    CHECK_EQ(kernel_stack.current, 0x0010'0000U - 0x000D'FFF0U);
    CHECK(!kernel_stack.peak_known);

    // A user process's SP selects its own guarded window instead.
    sp.bits = 0x07EF'0000U;
    CHECK(target.write_value("core", 1, sp));
    const krdbg::StackUsage user_stack = target.stack_usage();
    CHECK(user_stack.known());
    CHECK_EQ(user_stack.base, 0x07E0'1000U);
    CHECK_EQ(user_stack.top, 0x07F0'0000U);
    CHECK_EQ(user_stack.current, 0x07F0'0000U - 0x07EF'0000U);

    // The bump heap window is a machine constant; its occupancy is guest state
    // the debugger cannot read, so the count stays unknown.
    const krdbg::MemorySpan* heap = find_span(spans, "heap");
    CHECK(heap != nullptr);
    if (heap != nullptr) {
        CHECK(heap->role == krdbg::MemoryRole::Heap);
        CHECK_EQ(heap->base, 0x0030'0000U);
        CHECK_EQ(heap->reserved, 0x000F'0000U);
        CHECK(!heap->used_known);
    }
}

// Cross-adapter parity: the kr32, kr216 and kr232 suites run the same scripted
// display/input transcript from adapter_display_parity.h and compare it to one
// shared expected value. The adapters serve the common krcm terminal through the
// shared krdbg::GuestTextDisplay, so a per-VM copy of the wrapper shows up here.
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
