#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "doctest.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "krcm/app/app.h"
#include "krcm/surface2/help.h"
#include "krcm/surface2/model.h"

using namespace krcm;

namespace {

struct FakeApp final : app::App {
    app::Stop stop;
    app::Stats stats_value;
    std::string configure_error;
    bool configured = false;
    bool ran = false;
    std::uint64_t max_steps = 0;
    bool stats_flag = false;
    std::vector<std::string_view> guest_args;
    bool consume_stats = true;

    app::Result configure(app::Reader& reader) override {
        configured = true;
        max_steps = reader.number("--max-steps").value;
        if (consume_stats) {
            stats_flag = reader.flag("--stats");
        }
        if (!configure_error.empty()) {
            return app::Result{false, configure_error};
        }
        return {};
    }

    app::Stop run(const app::RunContext& context) override {
        ran = true;
        guest_args.assign(context.guest_args.begin(), context.guest_args.end());
        return stop;
    }

    app::Stats stats() const noexcept override { return stats_value; }
};

struct Captured {
    int status = 0;
    std::string out;
    std::string err;
};

// The driver's streams are captured through files in the test's working
// directory (the build tree), which is writable; the sandboxed temporary
// directory is not relied on here.
std::string read_all(std::FILE* file) {
    std::fflush(file);
    std::rewind(file);
    std::string text;
    char buffer[512];
    for (;;) {
        const std::size_t read = std::fread(buffer, 1, sizeof(buffer), file);
        if (read == 0) {
            break;
        }
        text.append(buffer, read);
    }
    return text;
}

std::string capture_name(const char* tag) {
    static std::atomic<unsigned long long> counter{0};
#if defined(_WIN32)
    const unsigned long pid = _getpid();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    return "krcm-app-" + std::string(tag) + "-" + std::to_string(pid) + "-" +
           std::to_string(counter.fetch_add(1)) + ".tmp";
}

template <typename AppType>
Captured run_app(AppType& app, std::initializer_list<std::string_view> words) {
    const std::string out_name = capture_name("out");
    const std::string err_name = capture_name("err");
    std::FILE* out = std::fopen(out_name.c_str(), "w+b");
    std::FILE* err = std::fopen(err_name.c_str(), "w+b");
    REQUIRE(out != nullptr);
    REQUIRE(err != nullptr);
    std::vector<std::string_view> argv(words.begin(), words.end());
    app::RunContext context;
    context.out = out;
    context.err = err;
    Captured captured;
    captured.status = app::run(argv, app, context);
    captured.out = read_all(out);
    captured.err = read_all(err);
    std::fclose(out);
    std::fclose(err);
    std::remove(out_name.c_str());
    std::remove(err_name.c_str());
    return captured;
}
}  // namespace

TEST_CASE("app: the executable names the machine") {
    CHECK(app::vm_for_executable("kr232") == surface2::VmId::Kr232);
    CHECK(app::vm_for_executable("kr216.exe") == surface2::VmId::Kr216);
    CHECK(app::vm_for_executable("C:\\tools\\kr32.exe") == surface2::VmId::Kr32);
    CHECK(app::vm_for_executable("/usr/bin/kr32") == surface2::VmId::Kr32);
    CHECK_FALSE(app::vm_for_executable("krc").has_value());
    CHECK_FALSE(app::vm_for_executable("kr232-dis.exe").has_value());
}

TEST_CASE("app: the stop kinds map to the contract statuses") {
    CHECK(app::status_for({app::StopKind::Clean, 7}) == 7);
    CHECK(app::status_for({app::StopKind::Clean, 0}) == 0);
    CHECK(app::status_for({app::StopKind::Budget, 0}) == 124);
    CHECK(app::status_for({app::StopKind::Trap, 0}) == 126);
    CHECK(app::status_for({app::StopKind::HostError, 0}) == 125);
    CHECK(app::status_for({app::StopKind::Usage, 0}) == 125);
}

TEST_CASE("app: parse, configure, run and map the guest status") {
    FakeApp fake;
    fake.stop = {app::StopKind::Clean, 42};
    const auto captured = run_app(fake, {"kr232", "vm", "game.kr232", "--max-steps", "250"});
    CHECK(captured.status == 42);
    CHECK(fake.configured);
    CHECK(fake.ran);
    CHECK(fake.max_steps == 250);
    CHECK(captured.out.empty());
    CHECK(captured.err.empty());
}

TEST_CASE("app: budget, trap and host-error stops are framed by the driver") {
    FakeApp fake;
    fake.stop = {app::StopKind::Budget, 3};
    CHECK(run_app(fake, {"kr232", "vm", "game.kr232"}).status == 124);
    fake.stop = {app::StopKind::Trap, 0};
    CHECK(run_app(fake, {"kr232", "vm", "game.kr232"}).status == 126);
    fake.stop = {app::StopKind::HostError, 0};
    CHECK(run_app(fake, {"kr232", "vm", "game.kr232"}).status == 125);
}

TEST_CASE("app: help, version and schema work before configure") {
    FakeApp fake;
    const auto help = run_app(fake, {"kr32", "vm", "x.kr32", "--help"});
    CHECK(help.status == 0);
    CHECK(help.out.find("krvm surface 2") != std::string::npos);
    CHECK_FALSE(fake.configured);
    CHECK_FALSE(fake.ran);

    const auto version = run_app(fake, {"kr32", "--version"});
    CHECK(version.status == 0);
    CHECK(version.out.find("krvm surface 2 (schema 2)") == 0);

    const auto schema = run_app(fake, {"kr216", "--dump-schema"});
    CHECK(schema.status == 0);
    CHECK(schema.out.find("\"schema_version\": 2") != std::string::npos);

    const auto command_help = run_app(fake, {"kr232", "help", "vm"});
    CHECK(command_help.status == 0);
    CHECK(command_help.out.find("run an image") != std::string::npos);
}

TEST_CASE("app: usage and host errors are one line and status 125") {
    FakeApp fake;
    const auto no_image = run_app(fake, {"kr232", "vm"});
    CHECK(no_image.status == 125);
    CHECK(no_image.err.find("kr232: 'vm' needs an image") != std::string::npos);

    const auto unknown_option = run_app(fake, {"kr232", "vm", "x.kr232", "--bogus"});
    CHECK(unknown_option.status == 125);
    CHECK(unknown_option.err.find("unknown option '--bogus'") != std::string::npos);

    const auto wrong_name = run_app(fake, {"kr99", "vm", "x"});
    CHECK(wrong_name.status == 125);
    CHECK(wrong_name.err.find("unknown machine executable") != std::string::npos);
    CHECK_FALSE(fake.configured);
}

TEST_CASE("app: a configure failure prints its message and stops before run") {
    FakeApp fake;
    fake.configure_error = "cannot load 'game.kr232'";
    const auto captured = run_app(fake, {"kr232", "vm", "game.kr232"});
    CHECK(captured.status == 125);
    CHECK(captured.err == "kr232: cannot load 'game.kr232'\n");
    CHECK(fake.configured);
    CHECK_FALSE(fake.ran);
}

TEST_CASE("app: stats are printed by the driver from the VM's Stats") {
    FakeApp fake;
    fake.stats_value = app::Stats{10, 20, 30, 40};
    const auto captured = run_app(fake, {"kr232", "vm", "game.kr232", "--stats"});
    CHECK(captured.status == 0);
    CHECK(captured.out.find("stats: instructions=10 cycles=20 traps=30 steps=40") !=
          std::string::npos);
    CHECK(fake.stats_flag);
}

TEST_CASE("app: guest arguments reach the run context") {
    FakeApp fake;
    const auto captured =
        run_app(fake, {"kr232", "vm", "game.kr232", "--", "--flag", "value"});
    CHECK(captured.status == 0);
    REQUIRE(fake.guest_args.size() == 2);
    CHECK(fake.guest_args[0] == "--flag");
    CHECK(fake.guest_args[1] == "value");
}

TEST_CASE("app: the reader records what the VM consumed") {
    struct Probe final : app::App {
        std::vector<std::string_view> unconsumed;
        app::Result configure(app::Reader& reader) override {
            unconsumed = reader.unconsumed();
            return {};
        }
        app::Stop run(const app::RunContext&) override { return {}; }
    };
    Probe probe;
    const auto captured = run_app(probe, {"kr232", "vm", "game.kr232", "--stats"});
    CHECK(captured.status == 0);
    // The probe consumed nothing, so the driver reports the set option as unused.
    REQUIRE(probe.unconsumed.size() == 1);
    CHECK(probe.unconsumed[0] == "--stats");
}
