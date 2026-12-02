#include "harness.h"

#include <krcm/app/app.h>
#include <krcm/surface2/model.h>
#include <krcm/surface2/parse.h>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// kr232's surface-2 conformance rows: the application layer parses the contract's
// options, the VM consumes every one it declares, and each command runs in process.
namespace s2 = krcm::surface2;
namespace app = krcm::app;

namespace {

std::vector<std::string_view> words(std::initializer_list<std::string_view> args) {
    return std::vector<std::string_view>(args.begin(), args.end());
}

int run_line(std::initializer_list<std::string_view> args) {
    auto application = app::make_app();
    CHECK(application != nullptr);
    if (!application) {
        return -1;
    }
    std::vector<std::string_view> argv(args.begin(), args.end());
    app::RunContext context;
    return app::run(argv, *application, context);
}

}  // namespace

TEST_CASE(kr232_configure_consumes_every_declared_vm_option) {
    const auto parsed = s2::parse(
        s2::VmId::Kr232,
        words({"vm", "image.kr232", "--base", "0x08000000", "--flat", "--user", "user.kr232",
               "--max-steps", "10", "--trace", "--stats", "--symbols", "symbols.txt",
               "--break", "0x100", "--break-max", "2", "--watch", "0x200",
               "--watch-page", "0x1000", "--watch-fp", "--console", "--display", "null",
               "--display-source", "text", "--screenshot", "shot.ppm",
               "--display-input", "hi", "--display-inputfile", KR232_ISA_PATH,
               "--dump", "display", "--dump", "frame-hash"}));
    CHECK(parsed.ok);
    if (!parsed.ok) {
        return;
    }
    auto application = app::make_app();
    CHECK(application != nullptr);
    if (!application) {
        return;
    }
    app::Reader reader(parsed.parsed);
    reader.set_vm(s2::VmId::Kr232);
    const app::Result result = application->configure(reader);
    CHECK(result.ok);
    // Every declared option on the line was taken; nothing set was ignored.
    CHECK(reader.unconsumed().empty());
}

TEST_CASE(kr232_vm_command_runs_a_kernel_image) {
    const int status =
        run_line({"kr232", "vm", KR232_FIXTURE_DIR "/kernel-gate.bin", "--base", "0x104",
                  "--max-steps", "100", "--display", "null", "--dump", "frame-hash"});
    CHECK(status == 0);
}

TEST_CASE(kr232_budget_stop_is_124) {
    const int status =
        run_line({"kr232", "vm", KR232_FIXTURE_DIR "/halt.bin", "--base", "0x08000000",
                  "--max-steps", "1", "--display", "null"});
    CHECK(status == 124);
}

TEST_CASE(kr232_dis_command_disassembles_a_flat_image) {
    CHECK(run_line({"kr232", "dis", KR232_FIXTURE_DIR "/kernel-gate.bin"}) == 0);
}

TEST_CASE(kr232_size_command_reads_a_container) {
    CHECK(run_line({"kr232", "size", KR232_FIXTURE_DIR "/halt.bin"}) == 0);
}

TEST_CASE(kr232_reports_usage_and_host_errors) {
    CHECK(run_line({"kr232", "vm"}) == 125);
    CHECK(run_line({"kr232", "vm", "does-not-exist.kr232"}) == 125);
    CHECK(run_line({"kr232", "dis", "does-not-exist.kr232"}) == 125);
}
