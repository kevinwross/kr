#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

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

struct CapturedRun {
    int status = -1;
    std::string error;
};

// Same as run_line, but collects the driver's stderr (the one-line usage
// diagnostic). The file lives in the test's working directory, not the system
// temp directory, because the test runs under the workspace write boundary.
CapturedRun run_captured(std::initializer_list<std::string_view> args) {
    CapturedRun result;
    auto application = app::make_app();
    check(application != nullptr, "make_app returns an app for a captured run");
    if (!application) {
        return result;
    }
    constexpr const char* kErrorFile = "kr32-app-test-stderr.txt";
    std::FILE* err = std::fopen(kErrorFile, "w+b");
    if (err == nullptr) {
        check(false, "open the captured stderr file");
        return result;
    }
    std::vector<std::string_view> argv(args.begin(), args.end());
    app::RunContext context;
    context.err = err;
    result.status = app::run(argv, *application, context);
    std::fflush(err);
    std::rewind(err);
    char buffer[1024];
    const std::size_t got = std::fread(buffer, 1, sizeof(buffer), err);
    result.error.assign(buffer, got);
    std::fclose(err);
    std::remove(kErrorFile);
    return result;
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

        // Range checks must run against the real image with the headless display:
        // with a missing image (or the default window on a headless host) an
        // unfixed binary would also return 125, which would prove nothing.
        const auto expect_out_of_range = [&](const char* option, const char* value,
                                             const char* maximum) {
            const std::string name = std::string("--") + option;
            const CapturedRun run =
                run_captured({"kr32", "vm", image, "--display", "null", name, value});
            check(run.status == 125,
                  (std::string(option) + " out-of-range value is a usage error").c_str());
            const std::string expected = "kr32: invalid value for '" + name + "': '" +
                                         value + "' (out of range: at most " +
                                         maximum + ")";
            check(run.error.find(expected) != std::string::npos,
                  (std::string(option) +
                   " out-of-range diagnostic names the limit")
                      .c_str());
        };
        expect_out_of_range("base", "4294967296", "4294967295");
        expect_out_of_range("ram", "4294967296", "4294967295");
        expect_out_of_range("fs-quota", "4294967296", "4294967295");
        expect_out_of_range("break", "4294967296", "4294967295");
        expect_out_of_range("watch", "4294967296", "4294967295");
        expect_out_of_range("watch-page", "4294967296", "4294967295");
        expect_out_of_range("break-max", "4294967296", "4294967295");
        expect_out_of_range("break-line", "4294967296", "2147483647");
        expect_out_of_range("run", "4294967296", "2147483647");
        expect_out_of_range("frames", "4294967296", "2147483647");
    }
    if (argc > 2) {
        const std::string exit_image(argv[2]);
        // A guest status above 8 bits reaches the driver whole; masking it would
        // turn 300 into 44.
        check(run_line({"kr32", "vm", "--display", "null", exit_image}) == 300,
              "the guest's whole-word status is the driver's status");
    }

    check(run_line({"kr32", "vm"}) == 125, "a missing image is a usage error");
    check(run_line({"kr32", "vm", "does-not-exist.kr32"}) == 125,
          "an unreadable image is a host error");
    check(run_line({"kr32", "dis", "does-not-exist.kr32"}) == 125,
          "dis reports an unreadable image");

    std::printf("kr32_app_test: %d failed check(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
