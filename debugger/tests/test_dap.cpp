#include "test_framework.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#include "cleanup_debug_fixture.h"
#include "dap_json.h"
#include "fake_debug_info.h"
#include "fake_target.h"
#include "krdbg/dap.h"
#include "krdbg/session.h"

namespace {

using krdbg::DebugSession;
using krdbg::FakeTarget;
using krdbg::dap::Server;
using krdbg::dap::ServerConfig;

struct Scene {
    std::unique_ptr<DebugSession> session;

    Scene() : Scene(std::make_unique<FakeTarget>(),
                    krdbg::make_fake_debug_info()) {}
    Scene(std::unique_ptr<krdbg::IDebugTarget> target,
          krdbg::DebugInfo info) {
        session = std::make_unique<DebugSession>(
            std::move(target),
            std::optional<krdbg::DebugInfo>{std::move(info)},
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
    }
};

std::string frame(const std::string& payload) {
    return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" +
           payload;
}

std::string request(long long seq, std::string_view command,
                    std::string_view arguments = "{}") {
    return frame("{\"seq\":" + std::to_string(seq) +
                 ",\"type\":\"request\",\"command\":\"" +
                 std::string(command) + "\",\"arguments\":" +
                 std::string(arguments) + "}");
}

struct Outcome {
    std::string output;
    int status = -1;
};

Outcome run_server(Scene& scene, ServerConfig config,
                   const std::string& transcript) {
    std::istringstream input(transcript);
    std::ostringstream output;
    Server server(*scene.session, std::move(config), input, output);
    Outcome outcome;
    outcome.status = server.serve();
    outcome.output = output.str();
    return outcome;
}

bool has(const std::string& text, std::string_view needle) {
    return text.find(needle) != std::string::npos;
}

std::size_t count_occurrences(const std::string& text, std::string_view needle) {
    std::size_t count = 0;
    std::size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
        ++count;
        position += needle.size();
    }
    return count;
}

// Walks the Content-Length frames of the output, so a test proves the wire form
// (and the byte counts Windows text mode would otherwise corrupt), not just that
// some JSON text appears.
bool frames_are_valid(const std::string& output) {
    std::size_t position = 0;
    while (position < output.size()) {
        const std::string header_marker = "Content-Length: ";
        if (output.compare(position, header_marker.size(), header_marker) != 0) {
            return false;
        }
        position += header_marker.size();
        const std::size_t line_end = output.find("\r\n", position);
        if (line_end == std::string::npos) {
            return false;
        }
        const long long length =
            std::strtoll(output.substr(position, line_end - position).c_str(),
                         nullptr, 10);
        if (length <= 0) {
            return false;
        }
        position = line_end + 2;
        if (output.compare(position, 2, "\r\n") != 0) {
            return false;
        }
        position += 2;
        if (position + static_cast<std::size_t>(length) > output.size()) {
            return false;
        }
        const std::string payload =
            output.substr(position, static_cast<std::size_t>(length));
        if (payload.empty() || payload.front() != '{' || payload.back() != '}') {
            return false;
        }
        position += static_cast<std::size_t>(length);
    }
    return true;
}

} // namespace

KRDBG_TEST(dap_json_round_trips) {
    using krdbg::dap::Json;
    Json value;
    std::string error;
    CHECK(Json::parse(
        "{\"seq\":3,\"ok\":true,\"name\":\"a\\\\b\\\"c\\n\",\"items\":[1,2,"
        "3.5,null],\"nested\":{\"empty\":{},\"list\":[]}}",
        value, error));
    CHECK(error.empty());
    CHECK(value.is_object());
    CHECK_EQ(value.int_field("seq"), 3);
    CHECK(value.bool_field("ok"));
    CHECK_EQ(value.string_field("name"), std::string("a\\b\"c\n"));
    const Json* items = value.find("items");
    CHECK(items != nullptr);
    CHECK(items != nullptr && items->is_array() && items->size() == 4);
    CHECK_EQ(value.dump(),
             std::string("{\"seq\":3,\"ok\":true,\"name\":\"a\\\\b\\\"c\\n\","
                         "\"items\":[1,2,3.5,null],\"nested\":{\"empty\":{},"
                         "\"list\":[]}}"));
    // What we build, we can read back.
    Json rebuilt_value;
    std::string rebuilt_error;
    CHECK(Json::parse(value.dump(), rebuilt_value, rebuilt_error));
}

KRDBG_TEST(dap_json_rejects_malformed) {
    using krdbg::dap::Json;
    for (const char* text : {"", "{", "{\"a\":}", "[1,]", "tru", "\"unterminated",
                             "{\"a\":1}x", "{\"a\" 1}"}) {
        Json value;
        std::string error;
        CHECK(!Json::parse(text, value, error));
        CHECK(!error.empty());
    }
}

KRDBG_TEST(dap_json_handles_escapes_and_unicode) {
    using krdbg::dap::Json;
    Json value;
    std::string error;
    CHECK(Json::parse("\"a\\u0041\\u00e9\\ud83d\\ude00\"", value, error));
    CHECK(error.empty());
    CHECK_EQ(value.as_string(),
             std::string("aA\xc3\xa9"
                         "\xf0\x9f\x98\x80"));
    // A control character in a dumped string is escaped, never emitted raw.
    Json built = Json::string("line\nbreak\ttab");
    CHECK_EQ(built.dump(), std::string("\"line\\nbreak\\ttab\""));
}

KRDBG_TEST(dap_initialize_and_framing) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    const Outcome outcome = run_server(
        scene, config,
        request(1, "initialize") +
            request(2, "disconnect", "{\"terminateDebuggee\":false}"));
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    CHECK(has(outcome.output, "\"command\":\"initialize\""));
    CHECK(has(outcome.output, "\"success\":true"));
    CHECK(has(outcome.output, "\"supportsConfigurationDoneRequest\":true"));
    CHECK(has(outcome.output, "\"supportsReadMemoryRequest\":true"));
    CHECK(has(outcome.output, "\"supportsSetVariable\":false"));
    CHECK(has(outcome.output, "\"event\":\"initialized\""));
    CHECK(has(outcome.output, "\"command\":\"disconnect\""));
}

KRDBG_TEST(dap_breakpoint_continue_stack_and_variables) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "setBreakpoints",
                          "{\"source\":{\"path\":\"examples/fake/main.c\"},"
                          "\"breakpoints\":[{\"line\":5}]}");
    transcript += request(3, "configurationDone");
    transcript += request(4, "continue", "{\"threadId\":1}");
    transcript += request(5, "threads");
    transcript += request(6, "stackTrace", "{\"threadId\":1}");
    transcript += request(7, "scopes", "{\"frameId\":1}");
    transcript += request(8, "variables", "{\"variablesReference\":100}");
    transcript += request(9, "evaluate", "{\"expression\":\"42\"}");
    transcript += request(10, "evaluate", "{\"expression\":\"$pc\"}");
    transcript += request(11, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    // The breakpoint at line 5 resolved to 0x1004 and fired.
    CHECK(has(outcome.output, "\"verified\":true"));
    CHECK(has(outcome.output, "\"reason\":\"entry\""));
    CHECK(has(outcome.output, "\"reason\":\"breakpoint\""));
    CHECK(has(outcome.output, "\"hitBreakpointIds\":[1]"));
    CHECK(has(outcome.output, "\"name\":\"main\""));
    CHECK(has(outcome.output, "\"path\":\"examples/fake/main.c\""));
    CHECK(has(outcome.output, "\"name\":\"Locals\""));
    CHECK(has(outcome.output, "\"name\":\"Registers\""));
    CHECK(has(outcome.output, "\"name\":\"Globals\""));
    CHECK(has(outcome.output, "\"name\":\"total\""));
    CHECK(has(outcome.output, "\"result\":\"42\""));
    // The register is formatted at its declared 32-bit width.
    CHECK(has(outcome.output, "\"result\":\"0x00001004\""));
}

KRDBG_TEST(dap_evaluate_variable_and_member_path) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "configurationDone");
    transcript += request(3, "stackTrace", "{\"threadId\":1}");
    transcript += request(4, "evaluate",
                          "{\"expression\":\"total\",\"frameId\":1}");
    transcript += request(5, "evaluate",
                          "{\"expression\":\"origin.x\",\"frameId\":1}");
    transcript += request(6, "evaluate",
                          "{\"expression\":\"no_such_thing\",\"frameId\":1}");
    transcript += request(7, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "\"command\":\"evaluate\",\"body\":{\"result\":"));
    CHECK(has(outcome.output, "\"type\":\"int\""));
    CHECK(has(outcome.output, "\"success\":false"));
    CHECK(has(outcome.output, "cannot evaluate 'no_such_thing'"));
}

KRDBG_TEST(dap_launch_handler_loads_the_program) {
    Scene scene;
    ServerConfig config;
    config.preloaded = false;
    bool invoked = false;
    std::string loaded_program;
    config.launch = [&](const krdbg::dap::LaunchRequest& launch,
                        krdbg::dap::LaunchResult& result,
                        std::string& error) {
        invoked = true;
        loaded_program = launch.program;
        if (launch.program == "missing.kr32") {
            error = "cannot open missing.kr32";
            return false;
        }
        result.loaded = true;
        result.program_path = launch.program;
        result.program_name = "fake.kr32";
        return true;
    };
    std::string transcript = request(1, "initialize");
    transcript += request(2, "launch",
                          "{\"program\":\"fake.kr32\",\"stopAtEntry\":true}");
    transcript += request(3, "configurationDone");
    transcript += request(4, "threads");
    transcript += request(5, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK(invoked);
    CHECK_EQ(loaded_program, std::string("fake.kr32"));
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "\"command\":\"launch\""));
    CHECK(has(outcome.output, "\"success\":true"));
    CHECK(has(outcome.output, "\"reason\":\"entry\""));
    CHECK(has(outcome.output, "\"program\":\"fake.kr32\""));
}

KRDBG_TEST(dap_launch_without_a_program_fails) {
    Scene scene;
    ServerConfig config;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "launch", "{}");
    transcript += request(3, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK(has(outcome.output, "\"success\":false"));
    CHECK(has(outcome.output, "launch names no program"));
}

KRDBG_TEST(dap_step_in_and_step_out) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "setBreakpoints",
                          "{\"source\":{\"path\":\"examples/fake/main.c\"},"
                          "\"breakpoints\":[{\"line\":5}]}");
    transcript += request(3, "configurationDone");
    transcript += request(4, "continue", "{\"threadId\":1}");
    transcript += request(5, "stepIn", "{\"threadId\":1}");
    transcript += request(6, "stepOut", "{\"threadId\":1}");
    transcript += request(7, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "\"command\":\"stepIn\""));
    CHECK(has(outcome.output, "\"command\":\"stepOut\""));
    CHECK(has(outcome.output, "\"reason\":\"step\""));
    // Stepping out of the outermost frame stops rather than running on.
    CHECK(has(outcome.output, "\"reason\":\"pause\""));
    CHECK(has(outcome.output, "no caller frame"));
}

KRDBG_TEST(dap_next_steps_over_cleanup_entries_without_double_stop) {
    Scene scene(std::make_unique<krdbg::test::CleanupTarget>(),
                krdbg::test::make_cleanup_debug_info());
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "configurationDone");
    transcript += request(3, "stackTrace", "{\"threadId\":1}");
    transcript += request(4, "next", "{\"threadId\":1}");
    transcript += request(5, "stackTrace", "{\"threadId\":1}");
    transcript += request(6, "next", "{\"threadId\":1}");
    transcript += request(7, "stackTrace", "{\"threadId\":1}");
    transcript += request(8, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    CHECK(has(outcome.output, "\"command\":\"next\""));
    // Entry line 3, closing-brace cleanup line 4, return cleanup line 5: each
    // appears once. The second `next` leaves the same-line cleanup records of
    // line 4 and lands on line 5 instead of double-stopping.
    CHECK_EQ(count_occurrences(outcome.output, "\"line\":3"), 1U);
    CHECK_EQ(count_occurrences(outcome.output, "\"line\":4"), 1U);
    CHECK_EQ(count_occurrences(outcome.output, "\"line\":5"), 1U);
}

KRDBG_TEST(dap_halt_sends_exited_and_terminated) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "configurationDone");
    // No breakpoint: the fake machine runs until it halts.
    transcript += request(3, "continue", "{\"threadId\":1}");
    transcript += request(4, "continue", "{\"threadId\":1}");
    transcript += request(5, "pause");
    transcript += request(6, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "\"event\":\"exited\""));
    CHECK(has(outcome.output, "\"event\":\"terminated\""));
    // A terminated program refuses to continue, and pause is documented as
    // unavailable on this synchronous transport.
    CHECK(has(outcome.output, "\"command\":\"continue\",\"message\":"));
    CHECK(has(outcome.output, "the debuggee has terminated"));
    CHECK(has(outcome.output, "pause is not available"));
}

KRDBG_TEST(dap_unknown_request_is_a_failed_response) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "zigzag");
    transcript += request(3, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "unsupported request 'zigzag'"));
    CHECK(has(outcome.output, "\"success\":false"));
}

KRDBG_TEST(dap_source_serves_a_configured_root) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::filesystem::path root;
#if defined(KRDBG_TEST_TEMP_DIR)
    root = std::filesystem::path(KRDBG_TEST_TEMP_DIR) / "dap-source";
#else
    root = std::filesystem::temp_directory_path() / "krdbg-dap-test";
#endif
    std::error_code code;
    std::filesystem::create_directories(root, code);
    {
        std::ofstream file(root / "unit.c");
        file << "int unit_source_marker = 1;\n";
    }
    {
        // A CRLF checkout must serve the same text as an LF one: the response
        // folds CR to LF instead of exposing the working tree's line endings.
        std::ofstream file(root / "crlf.c", std::ios::binary);
        file << "int crlf_marker = 2;\r\nsecond line\r\n";
    }
    if (!std::filesystem::exists(root / "unit.c", code)) {
        std::fprintf(stderr, "dap_source_serves_a_configured_root: cannot write %s\n",
                     (root / "unit.c").string().c_str());
    }
    config.source_roots = {root.string()};
    std::string transcript = request(1, "initialize");
    transcript += request(
        2, "source",
        "{\"source\":{\"path\":\"unit.c\"},\"sourceReference\":0}");
    transcript += request(
        3, "source",
        "{\"source\":{\"path\":\"crlf.c\"},\"sourceReference\":0}");
    transcript += request(4, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(has(outcome.output, "unit_source_marker"));
    CHECK(has(outcome.output, "crlf_marker = 2;\\nsecond line\\n"));
    CHECK(!has(outcome.output, "crlf_marker = 2;\\r"));
    std::filesystem::remove_all(root, code);
}

KRDBG_TEST(dap_malformed_framing_is_a_protocol_error) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    const Outcome outcome =
        run_server(scene, config, "Content-Length: 9\r\n\r\n{\"seq\":");
    CHECK_EQ(outcome.status, 2);
}

KRDBG_TEST(dap_frame_and_variable_references_expire_on_resume) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    std::string transcript = request(1, "initialize");
    transcript += request(2, "configurationDone");
    transcript += request(3, "stackTrace", "{\"threadId\":1}");
    transcript += request(4, "scopes", "{\"frameId\":1}");
    transcript += request(5, "variables", "{\"variablesReference\":100}");
    // Leave the stop: the frame and variable references approved there must no
    // longer resolve.
    transcript += request(6, "continue", "{\"threadId\":1}");
    transcript += request(7, "scopes", "{\"frameId\":1}");
    transcript += request(8, "variables", "{\"variablesReference\":100}");
    transcript += request(9, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    CHECK(has(outcome.output, "scopes needs a frameId from stackTrace"));
    CHECK(has(outcome.output, "unknown variablesReference 100"));
}

KRDBG_TEST(dap_variable_references_are_bounded_while_stopped) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    long long seq = 1;
    std::string transcript = request(seq++, "initialize");
    transcript += request(seq++, "configurationDone");
    transcript += request(seq++, "stackTrace",
                          "{\"threadId\":1,\"levels\":1}");
    // Each scopes call allocates at least one group; 1,100 calls exceed the
    // 1,024-entry bound, so the first group (reference 100) is evicted.
    for (int index = 0; index < 1100; ++index) {
        transcript += request(seq++, "scopes", "{\"frameId\":1}");
    }
    transcript += request(seq++, "variables", "{\"variablesReference\":100}");
    transcript += request(seq++, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    CHECK(has(outcome.output, "unknown variablesReference 100"));
}

KRDBG_TEST(dap_frame_references_are_bounded_while_stopped) {
    Scene scene;
    ServerConfig config;
    config.preloaded = true;
    long long seq = 1;
    std::string transcript = request(seq++, "initialize");
    transcript += request(seq++, "configurationDone");
    // `levels: 1` pins one frame ref per stackTrace call, so the id arithmetic
    // is exact regardless of how many frames the target's unwind reports.
    transcript += request(seq++, "stackTrace",
                          "{\"threadId\":1,\"levels\":1}");
    // The initial call created frame id 1; the next 1,100 calls create ids
    // 2..1101. The 1,024-entry bound evicts frame 1, while the newest frame
    // 1101 stays valid.
    for (int index = 0; index < 1100; ++index) {
        transcript += request(seq++, "stackTrace",
                              "{\"threadId\":1,\"levels\":1}");
    }
    transcript += request(seq++, "scopes", "{\"frameId\":1}");
    transcript += request(seq++, "scopes", "{\"frameId\":1101}");
    transcript += request(seq++, "disconnect", "{\"terminateDebuggee\":false}");
    const Outcome outcome = run_server(scene, config, transcript);
    CHECK_EQ(outcome.status, 0);
    CHECK(frames_are_valid(outcome.output));
    // Exactly the old frame is refused; the newest frame still returns a
    // Locals scope (the only successful scopes response in this transcript).
    // A failed response repeats its text in `message` and `body.error.format`,
    // so the one refused request appears twice on the wire.
    CHECK_EQ(count_occurrences(outcome.output,
                               "scopes needs a frameId from stackTrace"),
             2U);
    CHECK_EQ(count_occurrences(outcome.output, "\"name\":\"Locals\""), 1U);
}
