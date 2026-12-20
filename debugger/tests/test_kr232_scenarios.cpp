#include "test_framework.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "build_chain.h"
#include "kr232_adapter.h"
#include "krdbg/session.h"
#include "project_builder.h"

namespace host = krdbg::host;

namespace {

std::string fixture_dir() {
    const std::string path = KRDBG_KR232_FIXTURE;
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(0, slash);
}

std::string fixture(const char* name) {
    return fixture_dir() + "/" + name;
}

struct Loaded {
    krdbg::kr232adapter::LoadedProgram program;
    std::string error;
    bool ok = false;
};

Loaded load(const char* name) {
    Loaded loaded;
    loaded.ok = krdbg::kr232adapter::load_image(
        fixture(name), {}, loaded.program, loaded.error);
    return loaded;
}

krdbg::DebugSession make_session(Loaded& loaded) {
    auto reload = [](krdbg::IDebugTarget&, std::string&) { return true; };
    return krdbg::DebugSession(std::move(loaded.program.target),
                               loaded.program.info, reload);
}

// The first executable line of `function`, with its source path and line.
bool first_line(krdbg::DebugSession& session, const std::string& function,
                std::uint64_t& address, std::string& file, int& line) {
    const krdbg::DebugInfo& info = session.info();
    std::uint32_t function_id = 0;
    bool found = false;
    for (std::uint32_t index = 0;
         index < static_cast<std::uint32_t>(info.functions.size()); ++index) {
        if (info.functions[index].name == function) {
            function_id = index;
            found = true;
            break;
        }
    }
    if (!found) {
        // Not every fixture names its entry `main`; use the lowest executable
        // line with a source file instead.
        address = 0;
        for (const krdbg::LineInfo& candidate : info.lines) {
            if (address != 0 && candidate.address >= address) {
                continue;
            }
            for (const krdbg::SourceFile& source : info.sources) {
                if (source.id == candidate.source && !source.path.empty()) {
                    address = candidate.address;
                    line = static_cast<int>(candidate.line);
                    file = source.path;
                    break;
                }
            }
        }
        return address != 0 && !file.empty();
    }
    address = 0;
    for (const krdbg::LineInfo& candidate : info.lines) {
        if (candidate.function == function_id &&
            (address == 0 || candidate.address < address)) {
            address = candidate.address;
            line = static_cast<int>(candidate.line);
            for (const krdbg::SourceFile& source : info.sources) {
                if (source.id == candidate.source) {
                    file = source.path;
                    break;
                }
            }
        }
    }
    return address != 0 && !file.empty();
}

// The whole DISPLAY grid as text, one line per row, with NUL cells as spaces.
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

// The installed toolchain prefix the executed host rows use. A configure that
// has no installed prefix leaves it unset, and the toolchain-dependent rows
// report why they did nothing.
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
} // namespace

// A1/A4/A5: the image opens on a source line, a line breakpoint stops the run
// there, and an instruction step moves off the breakpoint.
KRDBG_TEST(kr232_scenario_breakpoint_and_step) {
    Loaded loaded = load("session.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    std::uint64_t address = 0;
    std::string file;
    int line = 0;
    CHECK(first_line(session, "main", address, file, line));
    const krdbg::LineInfo* at_pc = session.line_at(session.pc());
    CHECK(at_pc != nullptr);

    const krdbg::BreakpointId id = session.add_line_breakpoint(file, line);
    CHECK(id != krdbg::kInvalidBreakpoint);
    const krdbg::StopResult stopped = session.run(2000000);
    CHECK(stopped.kind == krdbg::StopKind::Retired);
    CHECK_EQ(session.pc(), address);
    const krdbg::LineInfo* stopped_line = session.line_at(session.pc());
    CHECK(stopped_line != nullptr);
    CHECK_EQ(static_cast<int>(stopped_line->line), line);

    const std::uint64_t before = session.pc();
    const krdbg::StopResult step = session.step(krdbg::StepMode::Instruction);
    CHECK(step.kind == krdbg::StopKind::Retired || step.kind == krdbg::StopKind::Halted ||
          step.kind == krdbg::StopKind::Fault);
    if (step.kind == krdbg::StopKind::Retired) {
        CHECK(session.pc() != before);
    }
}

// Pressing RUN or a step action while stopped on a breakpoint must execute the
// breakpoint instruction once instead of re-reporting the same stop. The
// exemption is one-shot: the breakpoint remains live for a later return.
KRDBG_TEST(kr232_scenario_run_and_step_resume_from_a_breakpoint) {
    Loaded loaded = load("session.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    std::uint64_t address = 0;
    std::string file;
    int line = 0;
    CHECK(first_line(session, "main", address, file, line));
    (void)session.add_line_breakpoint(file, line);
    const krdbg::StopResult stopped = session.run(2000000);
    CHECK(stopped.kind == krdbg::StopKind::Retired);
    CHECK_EQ(session.pc(), address);

    const std::uint64_t before_run = session.pc();
    session.resume_over_current_breakpoint();
    const krdbg::StopResult ran = session.run(1);
    CHECK(ran.kind == krdbg::StopKind::Budget);
    CHECK(session.pc() != before_run);

    // A fresh target for the step half: run to the same line breakpoint, then
    // step from it. The step must move off the breakpoint, not return unchanged.
    Loaded loaded_for_step = load("session.kr232");
    CHECK(loaded_for_step.ok);
    if (!loaded_for_step.ok) {
        return;
    }
    krdbg::DebugSession step_session = make_session(loaded_for_step);
    std::uint64_t step_address = 0;
    std::string step_file;
    int step_line = 0;
    CHECK(first_line(step_session, "main", step_address, step_file, step_line));
    (void)step_session.add_line_breakpoint(step_file, step_line);
    const krdbg::StopResult stopped_for_step = step_session.run(2000000);
    CHECK(stopped_for_step.kind == krdbg::StopKind::Retired);
    CHECK_EQ(step_session.pc(), step_address);
    const std::uint64_t before_step = step_session.pc();
    step_session.resume_over_current_breakpoint();
    const krdbg::StopResult stepped =
        step_session.step(krdbg::StepMode::LineIn);
    CHECK(stepped.kind != krdbg::StopKind::Fault);
    CHECK(step_session.pc() != before_step);
}

// A6/A7: a running frame exposes locals, and the unwind names at least one
// caller once a nested call has built its frame.
KRDBG_TEST(kr232_scenario_inspection_frames_and_locals) {
    Loaded loaded = load("nested_frames.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    // Stop inside `inner`, the frame that owns `x`; the caller's frame is
    // published as well. A correct unwind publishes main's caller (_start)
    // earlier than that, so waiting only for two frames could stop before the
    // nested call has been made.
    for (int step = 0; step < 20000; ++step) {
        const std::vector<krdbg::FrameView> current = session.call_stack();
        if (current.size() >= 2 && !current.empty() &&
            current.front().function == "inner") {
            break;
        }
        const krdbg::StopResult result =
            session.step(krdbg::StepMode::Instruction);
        if (result.kind != krdbg::StopKind::Retired) {
            break;
        }
    }
    const std::vector<krdbg::FrameView> frames = session.call_stack();
    CHECK(frames.size() >= 2);
    CHECK(!frames.empty());
    if (!frames.empty()) {
        CHECK(!frames.front().function.empty());
        CHECK_EQ(frames.front().function, std::string("inner"));
    }
    const std::vector<krdbg::VariableView> locals = session.locals(0);
    CHECK(!locals.empty());
}

// A8/A9: register and memory writes round-trip, and the disassembler decodes
// the current instruction with a positive length.
KRDBG_TEST(kr232_scenario_registers_memory_and_disassembly) {
    Loaded loaded = load("loaded.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);

    krdbg::ScalarValue value;
    CHECK(session.read_value("gpr", 6, value));
    value.bits = 0x1234;
    CHECK(session.write_value("gpr", 6, value));
    CHECK(session.read_value("gpr", 6, value));
    CHECK_EQ(value.bits, 0x1234U);

    const std::uint8_t bytes[4] = {0x11, 0x22, 0x33, 0x44};
    CHECK(session.write_memory(0x400, bytes));
    std::uint8_t read_back[4] = {};
    CHECK(session.read_memory(0x400, read_back));
    for (int index = 0; index < 4; ++index) {
        CHECK_EQ(read_back[index], bytes[index]);
    }

    krdbg::InstructionView instruction;
    CHECK(session.disassemble(session.pc(), instruction));
    CHECK(instruction.length > 0);
    CHECK(!instruction.mnemonic.empty());
}

// A10/A11: the session fixture writes a display byte and commits a frame. The
// console page is the debug serial stream, so it carries nothing here.
KRDBG_TEST(kr232_scenario_devices) {
    Loaded loaded = load("session.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    CHECK(session.com_port() != nullptr);
    CHECK(session.video() != nullptr);
    CHECK(session.text_display() != nullptr);
    if (session.com_port() == nullptr || session.video() == nullptr ||
        session.text_display() == nullptr) {
        return;
    }
    // The fixture writes one byte, draws and flips, then exits 7.
    (void)session.run(1000000);
    CHECK(display_text(session.text_display()).find('A') != std::string::npos);
    CHECK_EQ(serial_text(session.com_port()), std::string());

    krdbg::FramebufferView frame;
    CHECK(session.video()->frame(frame));
    CHECK(frame.width > 0);
    CHECK(frame.height > 0);
    CHECK(!frame.pixels.empty());
}

// A13: a kernel+user pair stops in the user program, runs its syscall and exits
// with the program's status.
KRDBG_TEST(kr232_scenario_kernel_pair) {
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    const bool ok = krdbg::kr232adapter::load_kernel(
        fixture("kernel.kr232"), fixture("userprint.kr232"), {}, loaded, error);
    CHECK(ok);
    if (!ok) {
        return;
    }
    CHECK(loaded.entry >= 0x08000000u);
    krdbg::DebugSession session(std::move(loaded.target), loaded.info,
                                [](krdbg::IDebugTarget&, std::string&) {
                                    return true;
                                });
    const std::uint64_t user_entry = loaded.entry;
    const krdbg::StopResult arrived = session.run_to_address(user_entry);
    CHECK(arrived.kind == krdbg::StopKind::Retired ||
          arrived.kind == krdbg::StopKind::Budget);
    CHECK_EQ(session.pc(), user_entry);
    const krdbg::StopResult halted = session.run(1000000);
    CHECK(halted.kind == krdbg::StopKind::Halted ||
          halted.kind == krdbg::StopKind::Fault);
    krdbg::ScalarValue status;
    CHECK(session.read_value("gpr", 2, status));
    CHECK_EQ(status.bits & 0xFFU, 3U);
}
// M7.25: the multi-file startrekng image. The build script writes it to
// build/startrekng-kr232/; when the tree has no image (for example a bare
// checkout that has not run the script) the test reports why it did nothing.
KRDBG_TEST(kr232_scenario_startrekng) {
    const std::string image = std::string(KRDBG_SOURCE_ROOT) +
                              "/build/startrekng-kr232/startrekng_script.kr232";
    std::error_code exists_error;
    if (!std::filesystem::exists(image, exists_error)) {
        return;
    }
    krdbg::kr232adapter::LoadedProgram loaded;
    std::string error;
    if (!krdbg::kr232adapter::load_image(image, {}, loaded, error)) {
        CHECK(false);
        return;
    }
    CHECK(loaded.target != nullptr);
    CHECK(loaded.info.has_value());
    if (!loaded.info.has_value()) {
        return;
    }
    CHECK(loaded.info->sources.size() >= 8U);
    CHECK(loaded.info->functions.size() >= 20U);
    {
        std::set<std::string> paths;
        for (const krdbg::SourceFile& source : loaded.info->sources) {
            CHECK(paths.insert(source.path).second);
        }
        std::set<std::uint32_t> source_ids;
        for (const krdbg::SourceFile& source : loaded.info->sources) {
            source_ids.insert(source.id);
        }
        for (const krdbg::LineInfo& line : loaded.info->lines) {
            CHECK(source_ids.count(line.source) == 1U);
        }
    }

    krdbg::DebugSession session(std::move(loaded.target), loaded.info,
                                [](krdbg::IDebugTarget&, std::string&) {
                                    return true;
                                });
    std::uint64_t address = 0;
    std::string file;
    int line = 0;
    CHECK(first_line(session, "main", address, file, line));
    CHECK(file.find("main_script.cpp") != std::string::npos);
    const krdbg::BreakpointId breakpoint =
        session.add_line_breakpoint(file, line);
    CHECK(breakpoint != krdbg::kInvalidBreakpoint);
    const krdbg::StopResult stopped = session.run(5000000);
    CHECK(stopped.kind == krdbg::StopKind::Retired);
    CHECK_EQ(session.pc(), address);
    // Run into the game's first frame: locals must be visible there.
    (void)session.run(2000);
    CHECK(!session.locals(0).empty());
    CHECK(!session.call_stack().empty());
    const std::uint64_t before = session.pc();
    (void)session.step(krdbg::StepMode::Instruction);
    CHECK(session.pc() != before);

    // A19: a breakpoint in another translation unit fires while the game runs.
    const krdbg::LineInfo* galaxy_line = nullptr;
    const krdbg::SourceFile* galaxy_source = nullptr;
    for (const krdbg::LineInfo& candidate : session.info().lines) {
        for (const krdbg::SourceFile& source : session.info().sources) {
            if (source.id == candidate.source &&
                source.path.find("galaxy.cpp") != std::string::npos) {
                galaxy_line = &candidate;
                galaxy_source = &source;
                break;
            }
        }
        if (galaxy_line != nullptr) {
            break;
        }
    }
    CHECK(galaxy_line != nullptr);
    if (galaxy_line != nullptr && galaxy_source != nullptr) {
        (void)session.add_line_breakpoint(
            galaxy_source->path, static_cast<int>(galaxy_line->line));
        const krdbg::StopResult in_galaxy = session.run(5000000);
        CHECK(in_galaxy.kind == krdbg::StopKind::Retired);
        const krdbg::LineInfo* stopped_at = session.line_at(session.pc());
        CHECK(stopped_at != nullptr);
        if (stopped_at != nullptr) {
            for (const krdbg::SourceFile& source : session.info().sources) {
                if (source.id == stopped_at->source) {
                    CHECK(source.path.find("galaxy.cpp") != std::string::npos);
                    break;
                }
            }
        }
    }

    // A20: stepping into Console::line shows `this`, and the scripted session
    // runs to completion with console output.
    const krdbg::LineInfo* console_line = nullptr;
    const krdbg::SourceFile* console_source = nullptr;
    for (const krdbg::LineInfo& candidate : session.info().lines) {
        for (const krdbg::SourceFile& source : session.info().sources) {
            if (source.id == candidate.source &&
                source.path.find("console.cpp") != std::string::npos) {
                console_line = &candidate;
                console_source = &source;
                break;
            }
        }
        if (console_line != nullptr) {
            break;
        }
    }
    CHECK(console_line != nullptr);
    if (console_line != nullptr && console_source != nullptr) {
        (void)session.add_line_breakpoint(
            console_source->path, static_cast<int>(console_line->line));
        const krdbg::StopResult in_console = session.run(5000000);
        CHECK(in_console.kind == krdbg::StopKind::Retired ||
              in_console.kind == krdbg::StopKind::Halted);
        bool saw_this = false;
        for (const krdbg::VariableView& local : session.locals(0)) {
            if (local.name == "this") {
                saw_this = true;
            }
        }
        CHECK(saw_this);
    }

    // A separate session runs the scripted game to its halt and drains COM.
    krdbg::kr232adapter::LoadedProgram again;
    if (!krdbg::kr232adapter::load_image(image, {}, again, error)) {
        CHECK(false);
        return;
    }
    krdbg::DebugSession completion(std::move(again.target), again.info,
                                   [](krdbg::IDebugTarget&, std::string&) {
                                       return true;
                                   });
    const krdbg::StopResult finished = completion.run(20000000);
    CHECK(finished.kind == krdbg::StopKind::Halted ||
          finished.kind == krdbg::StopKind::Fault);
    // The scripted session prints through stdio, which the kr232 runtime routes
    // to the DISPLAY terminal page; the console page is the debug serial stream
    // now, so it stays empty unless the guest writes it directly.
    krdbg::ITextDisplay* display = completion.text_display();
    CHECK(display != nullptr);
    std::size_t display_chars = 0;
    if (display != nullptr) {
        const std::string screen = display_text(display);
        for (char character : screen) {
            if (character != ' ' && character != '\n' && character != '.') {
                ++display_chars;
            }
        }
    }
    CHECK(display_chars > 0);
    CHECK_EQ(serial_text(completion.com_port()), std::string());
}
// A6: globals and aggregate expansion. The fixture has `struct Point
// points[2]` and `int total`; krc emits the type records and sized G records, so
// the array expands to two structs and each struct to x/y.
KRDBG_TEST(kr232_scenario_globals_and_members) {
    Loaded loaded = load("aggregate.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    const std::vector<krdbg::VariableView> globals = session.globals();
    const krdbg::VariableView* points = nullptr;
    const krdbg::VariableView* total = nullptr;
    for (const krdbg::VariableView& variable : globals) {
        if (variable.name == "points") {
            points = &variable;
        } else if (variable.name == "total") {
            total = &variable;
        }
    }
    CHECK(points != nullptr);
    CHECK(total != nullptr);
    if (points == nullptr || total == nullptr) {
        return;
    }
    CHECK_EQ(points->size, 16U);
    CHECK_EQ(total->size, 4U);
    CHECK(points->value == "[2]");

    const std::vector<krdbg::MemberView> elements = session.members(*points);
    CHECK_EQ(elements.size(), 2U);
    if (elements.size() == 2U) {
        CHECK(elements[0].has_children);
        const std::vector<krdbg::MemberView> fields = session.members(elements[0]);
        CHECK_EQ(fields.size(), 2U);
        if (fields.size() == 2U) {
            CHECK(fields[0].name == "x");
            CHECK(fields[1].name == "y");
        }
    }
}
// The DISPLAY device through the real kr232 adapter: printf writes the shared
// terminal page, the host line editor feeds getchar, and the console page stays
// the debug serial stream. The key/click queues are host input for the display;
// the kr232 runtime exposes line input, so those are asserted through the
// interface contract rather than a guest poll.
KRDBG_TEST(kr232_scenario_display_stdio_and_debug_serial) {
    Loaded loaded = load("display.kr232");
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    krdbg::DebugSession session = make_session(loaded);
    krdbg::ITextDisplay* display = session.text_display();
    CHECK(display != nullptr);
    if (display == nullptr) {
        return;
    }

    const krdbg::StopResult waiting = session.run(300000);
    CHECK(waiting.kind == krdbg::StopKind::Budget);
    CHECK(display_text(display).find("NAME?") != std::string::npos);

    CHECK(display->send_text("ada\n"));
    const krdbg::StopResult halted = session.run(500000);
    CHECK(halted.kind == krdbg::StopKind::Halted);

    const std::string screen = display_text(display);
    CHECK(screen.find("HELLO ada") != std::string::npos);
    CHECK(screen.find("DBG") == std::string::npos);
    krdbg::IComPort* port = session.com_port();
    CHECK(port != nullptr);
    CHECK_EQ(serial_text(port), std::string("DBG"));

    // Host key and cell-click input is accepted by the display even when the
    // guest has halted; the interface reports the queue as available.
    CHECK(display->send_key(static_cast<int>(krdbg::TextKey::Enter)));
    CHECK(display->send_click(
        2, 3, static_cast<std::uint16_t>(krdbg::TextButton::Left)));
}

namespace {

std::vector<std::string> stng_sources() {
    return {"device.cpp",       "galaxy.cpp",  "game.cpp",
            "klingon.cpp",      "kr232_display.cpp", "kr232_input.cpp",
            "library_computer.cpp", "main.cpp", "quadrant.cpp",
            "random.cpp",       "ship.cpp"};
}

std::vector<std::string> stng_libraries() {
    return {"cons", "display", "fb", "gfx", "input", "syscall6"};
}

bool has_token(const std::vector<std::string>& argv, const std::string& token) {
    for (const std::string& argument : argv) {
        if (argument == token) {
            return true;
        }
    }
    return false;
}

// The v2 stng document is single-target kr232. It writes only `kernel: null`
// under selections: runtime and libraries come from the kr232 catalog defaults
// that load_project applies when it validates the document against the catalog.
void check_stng_project(const host::ProjectLoad& loaded,
                        const krdbg::TargetCatalog& catalog) {
    CHECK_EQ(loaded.project.version, krdbg::project::kProjectFormatVersion);
    CHECK_EQ(loaded.project.target, std::string("kr232"));
    CHECK_EQ(loaded.project.name, std::string("startrekng"));
    CHECK(loaded.project.sources == stng_sources());
    CHECK_EQ(loaded.project.optimization, std::string("-O2"));
    CHECK(!loaded.project.listings);
    CHECK(loaded.project.far_calls);
    CHECK_EQ(loaded.project.entry, std::string("_start"));
    CHECK_EQ(loaded.project.base, std::string("0x200"));
    CHECK_EQ(loaded.project.output,
             std::string(".krdbg/build/kr232/debug/stng.kr232"));
    CHECK(loaded.project.include_paths.empty());
    CHECK(loaded.project.defines.empty());
    CHECK(loaded.project.custom_objects.empty());
    CHECK(loaded.project.external.empty());
    // Catalog-driven selections: the catalog default runtime is standard and
    // the default library set is all six packages; kernel is explicitly none,
    // so these examples are standalone user images, not kernel pairs.
    CHECK_EQ(catalog.target, std::string("kr232"));
    CHECK_EQ(catalog.default_optimization, std::string("-O2"));
    CHECK(catalog.supports_listings);
    CHECK(catalog.has_boot_groups());
    const krdbg::TargetCatalogGroup* runtime_group =
        catalog.find_group("runtime");
    CHECK(runtime_group != nullptr);
    if (runtime_group != nullptr) {
        const krdbg::TargetCatalogItem* standard =
            runtime_group->default_item();
        CHECK(standard != nullptr);
        if (standard != nullptr) {
            CHECK_EQ(standard->id, std::string("standard"));
            CHECK_EQ(standard->fallback, std::string("full"));
        }
    }
    const krdbg::TargetCatalogGroup* kernel_group =
        catalog.find_group("kernel");
    CHECK(kernel_group != nullptr);
    if (kernel_group != nullptr) {
        CHECK_EQ(kernel_group->items.size(), 1U);
        CHECK(kernel_group->allow_none);
        CHECK(kernel_group->default_item() == nullptr);
    }
    CHECK_EQ(loaded.project.selections.single("runtime"),
             std::string("standard"));
    CHECK(loaded.project.selections.for_group("libraries") ==
          stng_libraries());
    CHECK(loaded.project.selections.single("kernel").empty());
    CHECK(loaded.project.selections.for_group("kernel").empty());
}

} // namespace

// The startrekng external pilot (docs/project-workflow-implementation.md
// §5/§8). The checked-in `vm/kr232/examples/stng/startrekng.kr232proj` is a v2
// single-target document: the eleven shared program units, far-calls on every
// unit, `_start`/0x200, the catalog's default standard runtime and library
// package set, no kernel, and the external `build.cmake` recipe. This row loads
// it with the installed kr232 catalog, plans the external command without
// trust, builds only after the explicit confirmation, loads the image through
// the ordinary kr232 adapter and resolves sources and breakpoints in more than
// one program unit. It needs an installed toolchain (KRDBG_KRC_PREFIX, as the
// executed host rows do) and the merged tree's vm/ folder; without either it
// reports why it did nothing, like the committed-image startrekng row above.
KRDBG_TEST(kr232_scenario_stng_project) {
    const std::string prefix = environment_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    const std::filesystem::path project_root =
        std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path() / "vm" /
        "kr232" / "examples" / "stng";
    const std::filesystem::path project_file =
        project_root / "startrekng.kr232proj";
    std::error_code exists_error;
    if (!std::filesystem::is_directory(project_root, exists_error) ||
        !std::filesystem::exists(project_file, exists_error)) {
        return;
    }
    host::ToolchainPaths toolchain;
    std::string error;
    if (!host::discover_toolchain(prefix, toolchain, error)) {
        CHECK(false);
        return;
    }
    const krdbg::TargetCatalogLoadResult catalog_loaded =
        krdbg::load_target_catalog(
            krdbg::target_catalog_path_from_prefix(prefix, "kr232"));
    CHECK(catalog_loaded.ok);
    if (!catalog_loaded.ok) {
        return;
    }
    const host::ProjectLoad loaded = host::load_project(
        project_file.generic_string(), catalog_loaded.catalog);
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    check_stng_project(loaded, catalog_loaded.catalog);

    const host::ProjectBuilder builder(toolchain);
    host::ProjectBuildOptions options;
    options.target = "kr232";
    options.source_root = loaded.location.root;
    // The plan expands the command and asks for trust; the unconfirmed build
    // runs nothing at all.
    const host::ProjectBuildPlan plan =
        builder.plan(loaded.project, loaded.location, options);
    CHECK(plan.ok);
    CHECK(plan.external);
    CHECK(plan.requires_confirmation);
    CHECK_EQ(plan.commands.size(), 1U);
    CHECK(plan.image == project_root / "build" / "stng.kr232");
    if (!plan.commands.empty()) {
        for (const std::string& argument : plan.commands.front().argv) {
            CHECK(argument.find('<') == std::string::npos);
        }
    }
    const host::ProjectBuildResult untrusted =
        builder.build(loaded.project, loaded.location, options);
    CHECK(!untrusted.ok);
    CHECK(untrusted.commands.empty());

    // The explicit confirmation runs build.cmake and writes the pilot image.
    options.external_command_confirmed = true;
    const host::ProjectBuildResult built =
        builder.build(loaded.project, loaded.location, options);
    CHECK(built.ok);
    if (!built.ok) {
        return;
    }
    CHECK_EQ(built.commands.size(), 1U);
    CHECK(built.image == plan.image);
    CHECK(std::filesystem::exists(built.image, exists_error));
    CHECK(std::filesystem::file_size(built.image, exists_error) > 0U);

    // The image loads through the normal adapter path, with the project root as
    // the debug source root.
    krdbg::kr232adapter::LoadedProgram program;
    krdbg::kr232adapter::Options adapter_options;
    adapter_options.source_roots = {loaded.location.root};
    if (!krdbg::kr232adapter::load_image(built.image.generic_string(),
                                         adapter_options, program, error)) {
        CHECK(false);
        return;
    }
    CHECK(program.info.has_value());
    if (!program.info.has_value()) {
        return;
    }

    // Source resolution across the program units: every shared `.cpp` is in the
    // debug information and every recorded path resolves to a checked-in file.
    for (const std::string& unit : loaded.project.sources) {
        bool found = false;
        for (const krdbg::SourceFile& source : program.info->sources) {
            if (source.path.size() < unit.size() ||
                source.path.compare(source.path.size() - unit.size(),
                                    unit.size(), unit) != 0) {
                continue;
            }
            found = true;
            CHECK(std::filesystem::exists(source.path, exists_error));
        }
        CHECK(found);
    }

    // Breakpoints in two program units fire in execution order: main's entry in
    // main.cpp, then Game::run in game.cpp.
    krdbg::DebugSession session(
        std::move(program.target), program.info,
        [](krdbg::IDebugTarget&, std::string&) { return true; });
    struct Stop {
        const char* function;
        const char* source;
    };
    const Stop stops[] = {
        {"main", "main.cpp"},
        {"Game::run", "game.cpp"},
    };
    for (const Stop& stop : stops) {
        std::uint64_t address = 0;
        std::string file;
        int line = 0;
        const bool resolved = first_line(session, stop.function, address, file,
                                         line);
        CHECK(resolved);
        CHECK(file.find(stop.source) != std::string::npos);
        if (!resolved || address == 0) {
            return;
        }
        const krdbg::BreakpointId breakpoint =
            session.add_line_breakpoint(file, line);
        CHECK(breakpoint != krdbg::kInvalidBreakpoint);
        const krdbg::StopResult stopped = session.run(5000000);
        CHECK(stopped.kind == krdbg::StopKind::Retired);
        const krdbg::LineInfo* at = session.line_at(session.pc());
        CHECK(at != nullptr);
        bool named = false;
        if (at != nullptr) {
            for (const krdbg::SourceFile& source : session.info().sources) {
                if (source.id == at->source) {
                    named = source.path.find(stop.source) != std::string::npos;
                    break;
                }
            }
        }
        CHECK(named);
        // A session resumes from the stop address, so the breakpoint must be
        // removed before the next run or it would fire again immediately.
        session.remove_breakpoint(breakpoint);
    }
}

// The native project-build path for the same v2 project
// (docs/project-workflow-implementation.md §8). The document's kr232 fields
// express build.cmake's recipe through the catalog: the eleven program units
// in link order, far-calls, the default standard runtime and library packages,
// entry `_start` and base 0x200. The builder links with the kr232 default
// --gc-sections (the external recipe links without it). The standard runtime
// cannot resolve stng's libc/stdio calls, so the builder retries the program
// link with the catalog's `full` fallback item and compiles its runtime sources
// wide; the retry no longer links the old debug-runtime/far package objects.
// The image loads through the ordinary kr232 adapter, resolves every program
// unit and stops at breakpoints in main.cpp and game.cpp. The external command
// stays in the document (checked above); this row plans it beside the native
// build so the two paths cannot silently collapse into one. Like the other
// executed rows it needs an installed toolchain (KRDBG_KRC_PREFIX) and the
// merged tree's vm/ folder; without either it reports why it did nothing.
KRDBG_TEST(kr232_scenario_stng_native_project) {
    const std::string prefix = environment_value("KRDBG_KRC_PREFIX");
    if (prefix.empty()) {
        return;
    }
    const std::filesystem::path project_root =
        std::filesystem::path(KRDBG_SOURCE_ROOT).parent_path() / "vm" /
        "kr232" / "examples" / "stng";
    const std::filesystem::path project_file =
        project_root / "startrekng.kr232proj";
    std::error_code exists_error;
    if (!std::filesystem::is_directory(project_root, exists_error) ||
        !std::filesystem::exists(project_file, exists_error)) {
        return;
    }
    host::ToolchainPaths toolchain;
    std::string error;
    if (!host::discover_toolchain(prefix, toolchain, error)) {
        CHECK(false);
        return;
    }
    const krdbg::TargetCatalogLoadResult catalog_loaded =
        krdbg::load_target_catalog(
            krdbg::target_catalog_path_from_prefix(prefix, "kr232"));
    CHECK(catalog_loaded.ok);
    if (!catalog_loaded.ok) {
        return;
    }
    const host::ProjectLoad loaded = host::load_project(
        project_file.generic_string(), catalog_loaded.catalog);
    CHECK(loaded.ok);
    if (!loaded.ok) {
        return;
    }
    check_stng_project(loaded, catalog_loaded.catalog);

    const host::ProjectBuilder builder(toolchain);
    host::ProjectBuildOptions options;
    options.target = "kr232";
    options.source_root = loaded.location.root;
    // gc_sections stays unset: the builder's kr232 default is --gc-sections,
    // while the external build.cmake recipe links without it. The native row
    // exercises the builder's default rather than opting out.
    const host::ProjectBuildPlan plan = builder.plan(
        loaded.project, loaded.location, options,
        host::ProjectBuildMode::Native);
    CHECK(plan.ok);
    if (!plan.ok) {
        return;
    }
    CHECK(!plan.external);
    CHECK(!plan.requires_confirmation);
    CHECK_EQ(plan.target, std::string("kr232"));
    CHECK(plan.units == stng_sources());
    // Catalog-driven: the selected runtime item supplies only the startup, the
    // default library items supply the package units in selection order, and
    // no boot item was selected.
    CHECK_EQ(plan.runtime_item, std::string("standard"));
    CHECK(plan.library_items == stng_libraries());
    CHECK(!plan.has_kernel());
    CHECK(plan.kernel_item.empty());
    CHECK(plan.kernel.empty());
    CHECK(plan.kernel_map.empty());
    CHECK_EQ(plan.runtime_inputs.size(), 1U);
    CHECK_EQ(plan.library_inputs.size(), 7U);
    CHECK(plan.image == project_root / ".krdbg" / "build" / "kr232" /
                             "debug" / "stng.kr232");
    CHECK(plan.map ==
          std::filesystem::path(plan.image.generic_string() + ".map"));

    // Every user source and every catalog runtime/library source compiles with
    // the project's far-calls setting (11 + crt0 + seven package units = 19),
    // at the catalog-validated -O2 (the compiler default, so -O2 is not echoed
    // on argv) and without listings because the document sets listings false.
    std::size_t compile_count = 0;
    std::size_t listing_arguments = 0;
    for (const host::ProjectCommand& command : plan.commands) {
        if (command.kind != "compile") {
            continue;
        }
        ++compile_count;
        CHECK(has_token(command.argv, "--far-calls"));
        CHECK(has_token(command.argv, "--target=kr232"));
        CHECK(has_token(command.argv,
                        "--sysroot=" + toolchain.sysroot.generic_string()));
        for (const std::string& argument : command.argv) {
            if (argument.rfind("--listing=", 0) == 0) {
                ++listing_arguments;
            }
        }
    }
    CHECK_EQ(compile_count,
             plan.units.size() + plan.runtime_inputs.size() +
                 plan.library_inputs.size());
    CHECK_EQ(compile_count, 19U);
    CHECK_EQ(listing_arguments, 0U);

    const host::ProjectCommand* link = nullptr;
    for (const host::ProjectCommand& command : plan.commands) {
        if (command.kind == "link") {
            link = &command;
        }
    }
    CHECK(link != nullptr);
    if (link != nullptr) {
        CHECK(has_token(link->argv, "--target=kr232"));
        CHECK(has_token(link->argv, "--entry=_start"));
        CHECK(has_token(link->argv, "--base=0x200"));
        CHECK(has_token(link->argv, "--gc-sections"));
        CHECK(has_token(link->argv, "--map=" + plan.map.generic_string()));
        CHECK(has_token(link->argv,
                        "--source-root=" + loaded.location.root));
    }

    // The external build.cmake command is still planned by external mode, so
    // the native and external paths cannot silently collapse into one.
    const host::ProjectBuildPlan external = builder.plan(
        loaded.project, loaded.location, options,
        host::ProjectBuildMode::External);
    CHECK(external.ok);
    CHECK(external.external);
    CHECK(external.image == project_root / "build" / "stng.kr232");

    // Start from a clean target directory: the parity claim is about a cold
    // build, and it must not inherit artefacts from an earlier run.
    const host::ProjectCleanResult cleaned =
        builder.clean(loaded.project, loaded.location, options);
    CHECK(cleaned.ok);
    if (!cleaned.ok) {
        return;
    }
    const host::ProjectBuildResult built = builder.build(
        loaded.project, loaded.location, options,
        host::ProjectBuildMode::Native);
    CHECK(built.ok);
    if (!built.ok) {
        return;
    }
    CHECK(built.image == plan.image);
    CHECK(built.map == plan.map);
    CHECK(std::filesystem::exists(built.image, exists_error));
    CHECK(std::filesystem::file_size(built.image, exists_error) > 0U);
    CHECK(std::filesystem::exists(built.map, exists_error));
    CHECK(std::filesystem::file_size(built.map, exists_error) > 0U);

    // The standard runtime has no libc/stdio, so the first program link fails
    // and the builder retries with the catalog's `full` fallback item. The
    // retry compiles the catalog assets (libc_full/fileio_full/eh) and links
    // them; the old prebuilt debug-runtime/far package objects are gone.
    bool saw_catalog_libc = false;
    bool saw_catalog_fileio = false;
    bool saw_catalog_eh = false;
    bool saw_debug_runtime = false;
    bool saw_retry_link = false;
    for (const std::vector<std::string>& command : built.commands) {
        bool has_libc_object = false;
        bool has_gc = false;
        bool has_entry = false;
        for (const std::string& argument : command) {
            if (argument.find("runtime/libc_full.c") != std::string::npos) {
                saw_catalog_libc = true;
            }
            if (argument.find("runtime/fileio_full.s") != std::string::npos) {
                saw_catalog_fileio = true;
            }
            if (argument.find("runtime/eh.s") != std::string::npos) {
                saw_catalog_eh = true;
            }
            if (argument.find("debug-runtime") != std::string::npos) {
                saw_debug_runtime = true;
            }
            has_libc_object = has_libc_object ||
                argument.find("runtime-libc_full.kro") != std::string::npos;
            has_gc = has_gc || argument == "--gc-sections";
            has_entry = has_entry || argument == "--entry=_start";
        }
        if (has_libc_object && has_gc && has_entry) {
            saw_retry_link = true;
        }
    }
    CHECK(saw_catalog_libc);
    CHECK(saw_catalog_fileio);
    CHECK(saw_catalog_eh);
    CHECK(!saw_debug_runtime);
    CHECK(saw_retry_link);

    // The cache ran for the planned compiles; the fallback retry then discards
    // the manifest because it recompiles the units wide (documented builder
    // contract for a runtime-dependent retry; the next build starts cold).
    CHECK(built.cache.enabled);
    CHECK_EQ(built.cache.units, compile_count);
    CHECK(built.cache.manifest_discarded);

    // The image loads through the normal adapter path with the project root as
    // the debug source root.
    krdbg::kr232adapter::LoadedProgram program;
    krdbg::kr232adapter::Options adapter_options;
    adapter_options.source_roots = {loaded.location.root};
    if (!krdbg::kr232adapter::load_image(built.image.generic_string(),
                                         adapter_options, program, error)) {
        CHECK(false);
        return;
    }
    CHECK(program.info.has_value());
    if (!program.info.has_value()) {
        return;
    }

    // Source resolution under GC: all eleven program units were compiled
    // (plan.units), but the native link uses the kr232 default --gc-sections,
    // so the debug payload only carries the program units the linker kept. The
    // no-GC external image above carries all eleven; this image keeps a strict
    // subset. Every program source that is present resolves to a checked-in
    // file, and main.cpp and game.cpp must remain for the breakpoint checks.
    std::size_t retained_program_units = 0;
    bool saw_main_source = false;
    bool saw_game_source = false;
    for (const std::string& unit : stng_sources()) {
        bool found = false;
        for (const krdbg::SourceFile& source : program.info->sources) {
            if (source.path.size() < unit.size() ||
                source.path.compare(source.path.size() - unit.size(),
                                    unit.size(), unit) != 0) {
                continue;
            }
            found = true;
            CHECK(std::filesystem::exists(source.path, exists_error));
        }
        if (found) {
            ++retained_program_units;
        }
        saw_main_source = saw_main_source || (found && unit == "main.cpp");
        saw_game_source = saw_game_source || (found && unit == "game.cpp");
    }
    CHECK(retained_program_units > 0U);
    CHECK(retained_program_units < stng_sources().size());
    CHECK(saw_main_source);
    CHECK(saw_game_source);

    // Breakpoints in two program units fire in execution order: main's entry in
    // main.cpp, then Game::run in game.cpp, exactly as for the external pilot.
    krdbg::DebugSession session(
        std::move(program.target), program.info,
        [](krdbg::IDebugTarget&, std::string&) { return true; });
    struct Stop {
        const char* function;
        const char* source;
    };
    const Stop stops[] = {
        {"main", "main.cpp"},
        {"Game::run", "game.cpp"},
    };
    for (const Stop& stop : stops) {
        std::uint64_t address = 0;
        std::string file;
        int line = 0;
        const bool resolved = first_line(session, stop.function, address, file,
                                         line);
        CHECK(resolved);
        CHECK(file.find(stop.source) != std::string::npos);
        if (!resolved || address == 0) {
            return;
        }
        const krdbg::BreakpointId breakpoint =
            session.add_line_breakpoint(file, line);
        CHECK(breakpoint != krdbg::kInvalidBreakpoint);
        const krdbg::StopResult stopped = session.run(5000000);
        CHECK(stopped.kind == krdbg::StopKind::Retired);
        const krdbg::LineInfo* at = session.line_at(session.pc());
        CHECK(at != nullptr);
        bool named = false;
        if (at != nullptr) {
            for (const krdbg::SourceFile& source : session.info().sources) {
                if (source.id == at->source) {
                    named = source.path.find(stop.source) != std::string::npos;
                    break;
                }
            }
        }
        CHECK(named);
        session.remove_breakpoint(breakpoint);
    }

    // The image is a working image, not merely one that links. `initialize()`
    // waits for one console line ("Hit any key to accept command"), which the
    // host display feeds; the game's `run()` then returns normally, the machine
    // halts with status 0 and the display holds the introduction. The external
    // build.cmake pilot reports the same halt status for the same example.
    krdbg::ITextDisplay* display = session.text_display();
    CHECK(display != nullptr);
    if (display != nullptr) {
        CHECK(display->send_text("\n"));
    }
    const krdbg::StopResult halted = session.run(1000000);
    CHECK(halted.kind == krdbg::StopKind::Halted);
    krdbg::ScalarValue status;
    CHECK(session.read_value("gpr", 2, status));
    CHECK_EQ(status.bits & 0xFFU, 0U);
    if (display != nullptr) {
        const std::string screen = display_text(display);
        CHECK(screen.find("Super Star Trek") != std::string::npos);
        CHECK(screen.find("USS Enterprise") != std::string::npos);
    }
}
