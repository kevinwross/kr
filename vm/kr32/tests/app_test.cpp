#include <krcm/app/app.h>
#include <krcm/app/reader.h>
#include <krcm/surface2/model.h>
#include <krcm/surface2/parse.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

// kr32's surface-2 conformance rows: the application layer parses the contract's
// options, the VM consumes every one it declares, and each command runs in process.
// The guest image path is optional; the command rows pass the hello image.

namespace s2 = krcm::surface2;
namespace app = krcm::app;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "CHECK failed: %s\n", what);
    }
}

std::vector<std::string_view> words(std::initializer_list<std::string_view> args) {
    return std::vector<std::string_view>(args.begin(), args.end());
}

int run_line(std::initializer_list<std::string_view> args) {
    auto application = app::make_app();
    check(application != nullptr, "make_app returns an app");
    if (!application) {
        return -1;
    }
    std::vector<std::string_view> argv(args.begin(), args.end());
    app::RunContext context;
    return app::run(argv, *application, context);
}

void check_coverage() {
    const auto parsed = s2::parse(
        s2::VmId::Kr32,
        words({"vm", "image.kr32", "--base", "0x10000", "--flat", "--ram", "8M",
               "--max-steps", "10", "--trace", "--trace-tail", "--trace-leave",
               "--trace-sp", "--trace-fault", "--stats", "--symbols", "symbols.txt",
               "--break", "0x10000", "--break-max", "2", "--watch", "0x20000",
               "--watch-page", "0x20000", "--watch-fp", "--console",
               "--console-input", "hello", "--console-inputfile", KR32_DOC_PATH,
               "--serial-input", "serial", "--serial-inputfile", KR32_DOC_PATH,
               "--fs-root", ".", "--fs-quota", "1M", "--fs-read-only",
               "--display", "null", "--display-source", "framebuffer",
               "--display-font-scale", "120",
               "--screenshot", "out.ppm", "--keyboard-input", "hi",
               "--keyboard-inputfile", KR32_DOC_PATH,
               "--dump", "disassembly", "--dump", "display", "--dump", "frame-hash"}));
    check(parsed.ok, "the conformance line parses");
    if (!parsed.ok) {
        std::fprintf(stderr, "parse error: %s\n", parsed.error.c_str());
        return;
    }
    auto application = app::make_app();
    check(application != nullptr, "make_app returns an app for the coverage row");
    if (!application) {
        return;
    }
    app::Reader reader(parsed.parsed);
    reader.set_vm(s2::VmId::Kr32);
    const app::Result result = application->configure(reader);
    check(result.ok, "configure succeeds");
    check(reader.unconsumed().empty(), "every declared option is consumed");
}

}  // namespace

int main(int argc, char** argv) {
    check_coverage();

    if (argc > 1) {
        const std::string image(argv[1]);
        check(run_line({"kr32", "dis", image}) == 0, "dis exits 0");
        check(run_line({"kr32", "size", image}) == 0, "size exits 0");
        check(run_line({"kr32", "vm", "--display", "null", "--max-steps", "1000000", "--fs-root", ".",
                        image}) == 0,
              "vm runs the hello image to its guest exit");
        check(run_line({"kr32", "vm", "--display", "null", "--dump", "disassembly", "--max-steps", "10",
                        image}) == 0,
              "vm --dump disassembly exits 0");
    }

    check(run_line({"kr32", "vm"}) == 125, "a missing image is a usage error");
    check(run_line({"kr32", "vm", "does-not-exist.kr32"}) == 125,
          "an unreadable image is a host error");
    check(run_line({"kr32", "dis", "does-not-exist.kr32"}) == 125,
          "dis reports an unreadable image");

    std::printf("kr32_app_test: %d failed check(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
