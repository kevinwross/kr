#include <krcm/app/app.h>
#include <krcm/app/reader.h>
#include <krcm/surface2/model.h>
#include <krcm/surface2/parse.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

// kr216's surface-2 conformance rows: the application layer parses the contract's
// options, the VM consumes every one it declares, and each command runs in process.
// The guest image path is optional: the coverage row needs none, the command rows
// pass the hello image the guest rows built.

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
        s2::VmId::Kr216,
        words({"vm", "image.kr216", "--max-steps", "10", "--symbols", "symbols.txt",
               "--break", "0x0100", "--break-max", "2", "--watch", "0x0200",
               "--watch-page", "0x1000", "--watch-fp", "--console",
               "--console-input", "console hello", "--console-inputfile", KR216_ISA_PATH,
               "--display-input", "hi", "--display-inputfile", KR216_ISA_PATH,
               "--display", "null", "--display-font-scale", "120",
               "--screenshot", "shot.ppm", "--dump", "display",
               "--dump", "disassembly"}));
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
    reader.set_vm(s2::VmId::Kr216);
    const app::Result result = application->configure(reader);
    check(result.ok, "configure succeeds");
    check(reader.unconsumed().empty(), "every declared option is consumed");
}

}  // namespace

int main(int argc, char** argv) {
    check_coverage();

    // The commands run in process on the guest hello image the suite built.
    if (argc > 1) {
        const std::string image(argv[1]);
        check(run_line({"kr216", "dis", image}) == 0, "dis exits 0");
        check(run_line({"kr216", "size", image}) == 0, "size exits 0");
        check(run_line({"kr216", "vm", "--display", "null", "--max-steps", "1000000", image}) == 0,
              "vm runs the hello image to its guest exit");
        check(run_line({"kr216", "vm", "--display", "headless", "--max-steps", "1", image}) ==
                  125,
              "the retired --display headless spelling is a usage error");

        // An out-of-range function range in --symbols is a host error, not a silent
        // truncation to 16 bits.
        const char* symbols = "kr216_app_out_of_range.sym";
        {
            std::ofstream file(symbols, std::ios::binary | std::ios::trunc);
            if (file) {
                file << "function huge 0x10000-0x10010\n";
                file.close();
                check(run_line({"kr216", "vm", "--display", "null", "--max-steps", "1",
                                "--symbols", symbols, image}) == 125,
                      "an out-of-range symbol range is rejected");
                std::remove(symbols);
            } else {
                check(false, "cannot create the out-of-range symbol fixture");
            }
        }
        {
            std::ofstream file(symbols, std::ios::binary | std::ios::trunc);
            if (file) {
                file << "function huge 0x10000000000000000-0x10000000000000002\n";
                file.close();
                check(run_line({"kr216", "vm", "--display", "null", "--max-steps", "1",
                                "--symbols", symbols, image}) == 125,
                      "a symbol range overflowing strtoul is rejected");
                std::remove(symbols);
            } else {
                check(false, "cannot create the overflowing symbol fixture");
            }
        }
        {
            std::ofstream file(symbols, std::ios::binary | std::ios::trunc);
            if (file) {
                file << "function huge 0x10000-0xzz\n";
                file.close();
                check(run_line({"kr216", "vm", "--display", "null", "--max-steps", "1",
                                "--symbols", symbols, image}) == 125,
                      "an out-of-range symbol start with a malformed end is rejected");
                std::remove(symbols);
            } else {
                check(false, "cannot create the malformed symbol fixture");
            }
        }
        {
            std::ofstream file(symbols, std::ios::binary | std::ios::trunc);
            if (file) {
                file << "function bad not-a-range\n";
                file.close();
                check(run_line({"kr216", "vm", "--display", "null", "--max-steps", "1",
                                "--symbols", symbols, image}) == 125,
                      "a function line without a range is rejected");
                std::remove(symbols);
            } else {
                check(false, "cannot create the range-less symbol fixture");
            }
        }
    }

    // Usage and host errors are data, not crashes.
    check(run_line({"kr216", "vm"}) == 125, "a missing image is a usage error");
    check(run_line({"kr216", "vm", "does-not-exist.kr216"}) == 125,
          "an unreadable image is a host error");
    check(run_line({"kr216", "dis", "does-not-exist.kr216"}) == 125,
          "dis reports an unreadable image");

    std::printf("kr216_app_test: %d failed check(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
