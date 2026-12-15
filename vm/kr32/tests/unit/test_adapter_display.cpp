// The common display device under `kr32 dbg` (task: route SYS 60 in the
// debugger). `kr32 dbg` loads a guest through the krdbg adapter, which installs
// its own syscall handler; these cases prove that handler serves the family's
// canonical display block and that the debugger's DISPLAY view is the same host
// device: the guest's text appears in the frame and the view's key/text input
// reaches the guest's READ_LINE and GET_KEY polls.

#include "doctest.h"

#include "kr32_adapter.h"

#include "krdbg/target.h"

#include <memory>
#include <string>

namespace {

std::string image_path(const char* name) {
    return std::string(KR32_TEST_IMAGE_DIR) + "/" + name + ".kr32";
}

// The whole grid as rows joined by newlines, so a test can look for a known line
// without depending on which row the guest left it on.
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
            const krdbg::TextCell& cell =
                view.cells[static_cast<std::size_t>(row) *
                               static_cast<std::size_t>(view.cols) +
                           static_cast<std::size_t>(col)];
            text.push_back(cell.code >= 0x20 && cell.code <= 0x7E
                               ? static_cast<char>(cell.code)
                               : ' ');
        }
        text.push_back('\n');
    }
    return text;
}

bool load(const char* name, krdbg::kr32adapter::LoadedProgram& program) {
    krdbg::kr32adapter::Options options;
    std::string error;
    if (!krdbg::kr32adapter::load_standalone(image_path(name), options, program,
                                             error)) {
        return false;
    }
    return true;
}

}  // namespace

TEST_CASE("kr32 dbg: the adapter exposes the guest display device") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("display_debug_errors", program),
                    "the display_debug_errors image must load in the debugger");
    CHECK(program.target != nullptr);
    CHECK(program.target->layout(1).has_text_display);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);
    krdbg::TextDisplayView view;
    REQUIRE(display->frame(view));
    CHECK(view.rows == 30);
    CHECK(view.cols == 80);
    CHECK(view.cells.size() == 30U * 80U);
    CHECK(view.cursor.visible);
    CHECK_EQ(display->name(), std::string("DISPLAY"));
}

TEST_CASE("kr32 dbg: a loaded guest's display commands reach the host device") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("display_debug_errors", program),
                    "the display_debug_errors image must load in the debugger");
    REQUIRE(program.target != nullptr);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);

    // The guest checks INFO, output, wrappers and the canonical-block error
    // statuses itself and returns its failure count; the recorded line proves it
    // reached the same TextDisplay the debugger renders.
    const krdbg::StopResult stop = program.target->run(5'000'000);
    CHECK(program.target->halted());
    CHECK(stop.kind != krdbg::StopKind::Fault);
    const std::string screen = display_text(display);
    CHECK(screen.find("Debug display") != std::string::npos);
    CHECK_MESSAGE(screen.find("debug display ok") != std::string::npos,
                  "adapter display screen:\n" << screen);
}

TEST_CASE("kr32 dbg: DISPLAY input drives the guest's line editor and key queue") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("display_debug_input", program),
                    "the display_debug_input image must load in the debugger");
    REQUIRE(program.target != nullptr);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);

    // Run until the guest is polling READ_LINE. The program's guard is one
    // million polls, so a 50k-instruction budget stops inside the loop.
    (void)program.target->run(50'000);
    CHECK(!program.target->halted());

    // Typing through the debugger view is edited by the same line editor the
    // `kr32 vm` scripted source feeds.
    CHECK(display->send_text("ada\n"));
    (void)program.target->run(2'000'000);
    CHECK(!program.target->halted());

    // One key through the raw queue; the guest then writes what it received.
    CHECK(display->send_key('Z'));
    const krdbg::StopResult stop = program.target->run(8'000'000);
    CHECK(stop.kind != krdbg::StopKind::Fault);
    CHECK(program.target->halted());
    const std::string screen = display_text(display);
    CHECK_MESSAGE(screen.find("debug line=ada key=Z ok") != std::string::npos,
                  "adapter display screen:\n" << screen);
}

TEST_CASE("kr32 dbg: DISPLAY clicks are forwarded into the guest's click queue") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("display_debug_errors", program),
                    "the display_debug_errors image must load in the debugger");
    REQUIRE(program.target != nullptr);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);
    // send_click validates the cell coordinates before the shared device queue.
    CHECK(display->send_click(3, 4, static_cast<std::uint16_t>(1)));
    CHECK(!display->send_click(-1, 0, static_cast<std::uint16_t>(1)));
    CHECK(!display->send_key(-1));
}

TEST_CASE("kr32 dbg: printf/putchar reaches DISPLAY, not the debug serial") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("balanced_tree_cxx", program),
                    "the balanced_tree_cxx image must load in the debugger");
    REQUIRE(program.target != nullptr);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);
    const krdbg::StopResult stop = program.target->run(5'000'000);
    CHECK(stop.kind != krdbg::StopKind::Fault);
    CHECK(program.target->halted());
    const std::string screen = display_text(display);
    // The 30-name list scrolls the 25-row grid; the tail of the output remains.
    CHECK_MESSAGE(screen.find("Random integers in sorted order (20)") !=
                      std::string::npos,
                  "adapter display screen:\n" << screen);
    CHECK_MESSAGE(screen.find("Wozniak") != std::string::npos,
                  "adapter display screen:\n" << screen);
    std::uint8_t byte = 0;
    std::string serial;
    while (program.target->com_port() != nullptr &&
           program.target->com_port()->read_output(byte)) {
        serial.push_back(static_cast<char>(byte));
    }
    CHECK_EQ(serial, std::string());
}

TEST_CASE("kr32 dbg: krc's helloworld prints to DISPLAY, not the debug serial") {
    krdbg::kr32adapter::LoadedProgram program;
    REQUIRE_MESSAGE(load("helloworld_krc_cxx", program),
                    "the helloworld image must load in the debugger");
    REQUIRE(program.target != nullptr);
    krdbg::ITextDisplay* display = program.target->text_display();
    REQUIRE(display != nullptr);
    const krdbg::StopResult stop = program.target->run(1'000'000);
    CHECK(stop.kind != krdbg::StopKind::Fault);
    CHECK(program.target->halted());
    const std::string screen = display_text(display);
    CHECK_MESSAGE(screen.find("Hello, world!") != std::string::npos,
                  "adapter display screen:\n" << screen);
    std::uint8_t byte = 0;
    std::string serial;
    while (program.target->com_port() != nullptr &&
           program.target->com_port()->read_output(byte)) {
        serial.push_back(static_cast<char>(byte));
    }
    CHECK_EQ(serial, std::string());
}
