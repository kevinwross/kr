#include "test_framework.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "../src/http/http_api.h"
#include "../src/dap/dap_json.h"
#include "fake_debug_info.h"
#include "fake_target.h"
#include "krdbg/session.h"

namespace {

using krdbg::DebugSession;
using krdbg::FakeTarget;
using krdbg::dap::Json;
using krdbg::http::ServerConfig;
using krdbg::http::detail::Api;
using krdbg::http::detail::Response;

struct Scene {
    std::unique_ptr<DebugSession> session;
    std::unique_ptr<Api> api;

    explicit Scene(std::unique_ptr<FakeTarget> fake = nullptr) {
        if (!fake) {
            fake = std::make_unique<FakeTarget>();
        }
        session = std::make_unique<DebugSession>(
            std::move(fake),
            std::optional<krdbg::DebugInfo>{krdbg::make_fake_debug_info()},
            std::function<bool(krdbg::IDebugTarget&, std::string&)>{});
        ServerConfig config;
        config.frontend.preloaded = true;
        config.token = "test";
        api = std::make_unique<Api>(*session, config);
    }

    Response get(std::string_view path,
                 std::map<std::string, std::string> query = {}) {
        return api->handle("GET", path, query, {});
    }
    Response post(std::string_view path, std::string_view body,
                  std::map<std::string, std::string> query = {}) {
        return api->handle("POST", path, query, body);
    }
};

class FaultingFakeTarget : public FakeTarget {
public:
    krdbg::StopResult step_instruction() override {
        krdbg::StopResult result;
        result.kind = krdbg::StopKind::Fault;
        result.message = "trap 4 with no handler";
        result.fault = krdbg::FaultInfo{0x1234, "address error", true, 0x77};
        return result;
    }
    std::vector<krdbg::RawFrame> unwind() const override {
        return {krdbg::RawFrame{0x1234, 0x2000},
                krdbg::RawFrame{0x1000, 0x2100}};
    }
};

bool parse_response(const Response& response, Json& out) {
    std::string error;
    return Json::parse(response.body, out, error) && out.is_object();
}

std::string event_channel(const Json& event) {
    return event.string_field("channel");
}

std::string event_text(const Json& event) {
    return event.string_field("text");
}

}  // namespace

KRDBG_TEST(http_info_and_skill_catalog_are_available_before_a_load) {
    Scene scene;
    const Response info = scene.get("/v1/info");
    CHECK(info.status == 200);
    Json info_json;
    CHECK(parse_response(info, info_json));
    CHECK(info_json.string_field("apiVersion") == "1");
    CHECK(info_json.string_field("skillVersion") == "1");
    CHECK(info_json.string_field("schemaVersion") == "1");
    CHECK(info_json.bool_field("loaded"));
    CHECK(info_json.find("limits") != nullptr);

    const Response catalog = scene.get("/v1/skills");
    CHECK(catalog.status == 200);
    Json catalog_json;
    CHECK(parse_response(catalog, catalog_json));
    const Json* skills = catalog_json.find("skills");
    CHECK(skills != nullptr && skills->is_array());
    CHECK(skills != nullptr && skills->size() == 2);

    const Response guide = scene.get("/v1/skills/debugging");
    CHECK(guide.status == 200);
    CHECK(guide.content_type.find("text/markdown") != std::string::npos);
    CHECK(guide.body.find("/v1/io") != std::string::npos);
    const Response io_guide = scene.get("/v1/skills/io-and-replay");
    CHECK(io_guide.status == 200);
    CHECK(io_guide.body.find("untilInstruction") != std::string::npos);

    const Response schema = scene.get("/v1/schema");
    CHECK(schema.status == 200);
    CHECK(schema.body.find("\"openapi\"") != std::string::npos);
    CHECK(schema.body.find("\"/v1/io\"") != std::string::npos);

    const Response missing = scene.get("/v1/skills/nope");
    CHECK(missing.status == 404);
}

KRDBG_TEST(http_io_reads_cursor_tail_range_and_duplicate_views) {
    Scene scene;
    auto& log = scene.session->io_log();
    log.append(krdbg::DebugIoChannel::Stdout, "hello ", 10, 0x100);
    log.append(krdbg::DebugIoChannel::Display, "hello ", 10, 0x100);
    log.append(krdbg::DebugIoChannel::Stdout, "world\n", 20, 0x200);
    log.append(krdbg::DebugIoChannel::Display, "world\n", 20, 0x200);
    log.append(krdbg::DebugIoChannel::Stderr, "err\n", 30, 0x300);
    log.append(krdbg::DebugIoChannel::Display, "err\n", 30, 0x300);

    const Response all = scene.get(
        "/v1/io", {{"channels", "stdout,display,stderr"}});
    CHECK(all.status == 200);
    Json all_json;
    CHECK(parse_response(all, all_json));
    CHECK(all_json.string_field("mode") == "lines");
    const Json* events = all_json.find("events");
    CHECK(events != nullptr && events->is_array());
    CHECK(events != nullptr && events->size() == 2);
    if (events != nullptr && events->size() == 2) {
        const Json& first = events->elements()[0];
        const Json* channels = first.find("channels");
        CHECK(channels != nullptr && channels->is_array() && channels->size() == 2);
        if (channels != nullptr && channels->size() == 2) {
            CHECK(channels->elements()[0].as_string() == "stdout");
            CHECK(channels->elements()[1].as_string() == "display");
        }
        CHECK(event_text(first) == "hello world\n");
        CHECK(first.int_field("seq") == 1);
        CHECK(first.int_field("instructions") == 10);
        CHECK(first.string_field("pc") == "0x100");

        const Json& second = events->elements()[1];
        const Json* second_channels = second.find("channels");
        CHECK(second_channels != nullptr && second_channels->size() == 2);
        if (second_channels != nullptr && second_channels->size() == 2) {
            CHECK(second_channels->elements()[0].as_string() == "stderr");
            CHECK(second_channels->elements()[1].as_string() == "display");
        }
        CHECK(event_text(second) == "err\n");
        CHECK(second.int_field("seq") == 5);
    }

    // The verbose form keeps the original per-character shape.
    const Response raw = scene.get(
        "/v1/io", {{"channels", "stdout,display,stderr"}, {"mode", "events"}});
    CHECK(raw.status == 200);
    Json raw_json;
    CHECK(parse_response(raw, raw_json));
    CHECK(raw_json.string_field("mode") == "events");
    const Json* raw_events = raw_json.find("events");
    CHECK(raw_events != nullptr && raw_events->size() == 6);
    if (raw_events != nullptr && raw_events->size() == 6) {
        CHECK(event_channel(raw_events->elements()[0]) == "stdout");
        CHECK(event_channel(raw_events->elements()[1]) == "display");
        CHECK(event_channel(raw_events->elements()[4]) == "stderr");
        CHECK(event_channel(raw_events->elements()[5]) == "display");
        CHECK(event_text(raw_events->elements()[0]) == "hello ");
        CHECK(raw_events->elements()[0].int_field("instructions") == 10);
        CHECK(raw_events->elements()[0].string_field("pc") == "0x100");
    }
    const Response alias = scene.get(
        "/v1/io", {{"channels", "stderr"}, {"verbose", "1"}});
    CHECK(alias.status == 200);
    Json alias_json;
    CHECK(parse_response(alias, alias_json));
    CHECK(alias_json.string_field("mode") == "events");
    CHECK(alias_json.find("events") != nullptr &&
          alias_json.find("events")->size() == 1);
    if (alias_json.find("events") != nullptr &&
        alias_json.find("events")->size() == 1) {
        CHECK(event_channel(alias_json.find("events")->elements()[0]) == "stderr");
    }

    std::map<std::string, std::string> stderr_cursor{{"channels", "stderr"}};
    const Response stderr_only = scene.get("/v1/io", stderr_cursor);
    CHECK(stderr_only.status == 200);
    Json stderr_json;
    CHECK(parse_response(stderr_only, stderr_json));
    CHECK(stderr_json.find("events") != nullptr &&
          stderr_json.find("events")->size() == 1);
    if (stderr_json.find("events") != nullptr &&
        stderr_json.find("events")->size() == 1) {
        CHECK(event_text(stderr_json.find("events")->elements()[0]) == "err\n");
    }
    CHECK(stderr_json.find("next") != nullptr);
    CHECK(stderr_json.find("next")->int_field("stderr") == 4);

    std::map<std::string, std::string> after_first{
        {"channels", "stdout"}, {"cursor.stdout", "6"}};
    const Response later = scene.get("/v1/io", after_first);
    CHECK(later.status == 200);
    Json later_json;
    CHECK(parse_response(later, later_json));
    CHECK(later_json.find("events") != nullptr &&
          later_json.find("events")->size() == 1);
    if (later_json.find("events") != nullptr &&
        later_json.find("events")->size() == 1) {
        CHECK(event_text(later_json.find("events")->elements()[0]) == "world\n");
        const Json* channels = later_json.find("events")->elements()[0].find("channels");
        CHECK(channels != nullptr && channels->size() == 1);
        if (channels != nullptr && channels->size() == 1) {
            CHECK(channels->elements()[0].as_string() == "stdout");
        }
    }

    const Response misaligned = scene.get(
        "/v1/io", {{"channels", "stdout,display"}, {"cursor.stdout", "6"}});
    CHECK(misaligned.status == 200);
    Json misaligned_json;
    CHECK(parse_response(misaligned, misaligned_json));
    const Json* misaligned_records = misaligned_json.find("events");
    CHECK(misaligned_records != nullptr && misaligned_records->size() == 3);
    if (misaligned_records != nullptr && misaligned_records->size() == 3) {
        for (int index = 0; index < 3; ++index) {
            const Json* channels =
                misaligned_records->elements()[index].find("channels");
            CHECK(channels != nullptr && channels->size() == 1);
        }
    }

    std::map<std::string, std::string> tail{
        {"channels", "stdout"}, {"tailBytes", "6"}};
    const Response tail_response = scene.get("/v1/io", tail);
    CHECK(tail_response.status == 200);
    Json tail_json;
    CHECK(parse_response(tail_response, tail_json));
    CHECK(tail_json.find("events") != nullptr &&
          tail_json.find("events")->size() == 1);
    if (tail_json.find("events") != nullptr &&
        tail_json.find("events")->size() == 1) {
        CHECK(event_text(tail_json.find("events")->elements()[0]) == "world\n");
    }

    std::map<std::string, std::string> range{
        {"channels", "stdout"}, {"rangeStart", "0"}, {"rangeStop", "5"}};
    const Response range_response = scene.get("/v1/io", range);
    CHECK(range_response.status == 200);
    Json range_json;
    CHECK(parse_response(range_response, range_json));
    CHECK(range_json.find("events") != nullptr &&
          range_json.find("events")->size() == 1);
    if (range_json.find("events") != nullptr &&
        range_json.find("events")->size() == 1) {
        CHECK(event_text(range_json.find("events")->elements()[0]) == "hello");
        const Json* channels = range_json.find("events")->elements()[0].find("channels");
        CHECK(channels != nullptr && channels->size() == 1);
        if (channels != nullptr && channels->size() == 1) {
            CHECK(channels->elements()[0].as_string() == "stdout");
        }
    }
    CHECK(range_json.int_field("nextOffset") == 5);
    CHECK(!range_json.bool_field("truncatedFromStart"));

    std::map<std::string, std::string> capped{
        {"channels", "stdout,display"},
        {"maxBytesPerStream", "4"},
        {"maxTotalBytes", "6"}};
    const Response capped_response = scene.get("/v1/io", capped);
    CHECK(capped_response.status == 200);
    Json capped_json;
    CHECK(parse_response(capped_response, capped_json));
    CHECK(capped_json.bool_field("truncated"));
    CHECK(capped_json.find("hasMore") != nullptr);
    CHECK(capped_json.find("next") != nullptr);
    CHECK(capped_json.find("next")->int_field("stdout") == 4);
    CHECK(capped_json.find("next")->int_field("display") == 4);
    CHECK(capped_json.find("events") != nullptr &&
          capped_json.find("events")->size() == 1);
    if (capped_json.find("events") != nullptr &&
        capped_json.find("events")->size() == 1) {
        const Json& event = capped_json.find("events")->elements()[0];
        CHECK(event_text(event) == "hell");
        const Json* channels = event.find("channels");
        CHECK(channels != nullptr && channels->size() == 2);
        if (channels != nullptr && channels->size() == 2) {
            CHECK(channels->elements()[0].as_string() == "stdout");
            CHECK(channels->elements()[1].as_string() == "display");
        }
    }

    const Response bad_range = scene.get(
        "/v1/io", {{"channels", "stdout,stderr"}, {"rangeStart", "0"},
                   {"rangeStop", "1"}});
    CHECK(bad_range.status == 400);
    const Response bad_channel = scene.get("/v1/io", {{"channels", "bogus"}});
    CHECK(bad_channel.status == 400);
    const Response bad_limit = scene.get(
        "/v1/io", {{"channels", "stdout"}, {"maxBytesPerStream", "70000"}});
    CHECK(bad_limit.status == 400);
    const Response bad_mode = scene.get("/v1/io", {{"mode", "bogus"}});
    CHECK(bad_mode.status == 400);
    const Response bad_verbose = scene.get("/v1/io", {{"verbose", "2"}});
    CHECK(bad_verbose.status == 400);
}

KRDBG_TEST(http_io_ring_overflow_is_reported_per_channel) {
    Scene scene;
    std::string chunk(1024, 'z');
    for (int repeat = 0; repeat < 1100; ++repeat) {
        scene.session->io_log().append(krdbg::DebugIoChannel::Stderr, chunk,
                                        static_cast<std::uint64_t>(repeat), 0x1000);
    }
    const Response response = scene.get("/v1/io", {{"channels", "stderr"}});
    CHECK(response.status == 200);
    Json json;
    CHECK(parse_response(response, json));
    CHECK(json.find("dropped") != nullptr);
    CHECK(json.find("dropped")->int_field("stderr") == 1100 * 1024 - 1024 * 1024);
    CHECK(json.find("earliestOffset") != nullptr);
    CHECK(json.find("hasMore") != nullptr && json.find("hasMore")->bool_field("stderr"));
    CHECK(json.bool_field("truncated"));
    CHECK(json.string_field("mode") == "lines");
    CHECK(json.find("events") != nullptr && json.find("events")->size() == 32);
    if (json.find("events") != nullptr && json.find("events")->size() == 32) {
        const Json& first = json.find("events")->elements()[0];
        CHECK(event_text(first) == std::string(128, 'z'));
        const Json* channels = first.find("channels");
        CHECK(channels != nullptr && channels->is_array() && channels->size() == 1);
        if (channels != nullptr && channels->size() == 1) {
            CHECK(channels->elements()[0].as_string() == "stderr");
        }
    }
    CHECK(json.find("next") != nullptr &&
          json.find("next")->int_field("stderr") ==
              (1100 * 1024 - 1024 * 1024) + 4096);

    const Response verbose = scene.get(
        "/v1/io", {{"channels", "stderr"}, {"mode", "events"}});
    CHECK(verbose.status == 200);
    Json verbose_json;
    CHECK(parse_response(verbose, verbose_json));
    CHECK(verbose_json.find("events") != nullptr &&
          verbose_json.find("events")->size() == 4);
}

KRDBG_TEST(http_io_line_chunks_merge_only_real_mirrors) {
    Scene scene;
    auto& log = scene.session->io_log();
    log.append(krdbg::DebugIoChannel::Stdout, "abc\n\n", 5, 0x10);
    log.append(krdbg::DebugIoChannel::Display, "abc\n\n", 5, 0x10);
    const std::string long_line = std::string(130, 'x') + "\n";
    log.append(krdbg::DebugIoChannel::Stdout, long_line, 7, 0x20);
    log.append(krdbg::DebugIoChannel::Display, long_line, 7, 0x20);

    const Response response = scene.get(
        "/v1/io", {{"channels", "stdout,display"}});
    CHECK(response.status == 200);
    Json json;
    CHECK(parse_response(response, json));
    const Json* records = json.find("events");
    CHECK(records != nullptr && records->size() == 4);
    if (records != nullptr && records->size() == 4) {
        CHECK(event_text(records->elements()[0]) == "abc\n");
        CHECK(event_text(records->elements()[1]) == "\n");
        CHECK(event_text(records->elements()[2]) == std::string(128, 'x'));
        CHECK(event_text(records->elements()[3]) == "xx\n");
        for (int index = 0; index < 4; ++index) {
            const Json* channels = records->elements()[index].find("channels");
            CHECK(channels != nullptr && channels->size() == 2);
            if (channels != nullptr && channels->size() == 2) {
                CHECK(channels->elements()[0].as_string() == "stdout");
                CHECK(channels->elements()[1].as_string() == "display");
            }
        }
        CHECK(records->elements()[0].int_field("instructions") == 5);
        CHECK(records->elements()[0].int_field("seq") == 1);
        CHECK(records->elements()[0].string_field("pc") == "0x10");
        CHECK(records->elements()[2].int_field("instructions") == 7);
        CHECK(records->elements()[2].int_field("seq") == 3);
        CHECK(records->elements()[2].string_field("pc") == "0x20");
    }

    const Response single = scene.get("/v1/io", {{"channels", "stdout"}});
    CHECK(single.status == 200);
    Json single_json;
    CHECK(parse_response(single, single_json));
    const Json* single_records = single_json.find("events");
    CHECK(single_records != nullptr && single_records->size() == 4);
    if (single_records != nullptr && single_records->size() == 4) {
        CHECK(event_text(single_records->elements()[2]) == std::string(128, 'x'));
        const Json* channels = single_records->elements()[0].find("channels");
        CHECK(channels != nullptr && channels->size() == 1);
        if (channels != nullptr && channels->size() == 1) {
            CHECK(channels->elements()[0].as_string() == "stdout");
        }
    }

    // Unrelated streams that happen to emit identical text/attribution stay separate.
    Scene non_mirror;
    non_mirror.session->io_log().append(
        krdbg::DebugIoChannel::Stdout, "same\n", 10, 0x100);
    non_mirror.session->io_log().append(
        krdbg::DebugIoChannel::Stderr, "same\n", 10, 0x100);
    const Response separate = non_mirror.get(
        "/v1/io", {{"channels", "stdout,stderr"}});
    CHECK(separate.status == 200);
    Json separate_json;
    CHECK(parse_response(separate, separate_json));
    const Json* separate_records = separate_json.find("events");
    CHECK(separate_records != nullptr && separate_records->size() == 2);
    if (separate_records != nullptr && separate_records->size() == 2) {
        for (int index = 0; index < 2; ++index) {
            const Json* channels = separate_records->elements()[index].find("channels");
            CHECK(channels != nullptr && channels->size() == 1);
        }
    }

    // A mirror line only collapses when attribution agrees.
    Scene mismatch;
    mismatch.session->io_log().append(
        krdbg::DebugIoChannel::Stdout, "dup\n", 10, 0x100);
    mismatch.session->io_log().append(
        krdbg::DebugIoChannel::Display, "dup\n", 11, 0x100);
    const Response mismatch_response = mismatch.get(
        "/v1/io", {{"channels", "stdout,display"}});
    CHECK(mismatch_response.status == 200);
    Json mismatch_json;
    CHECK(parse_response(mismatch_response, mismatch_json));
    const Json* mismatch_records = mismatch_json.find("events");
    CHECK(mismatch_records != nullptr && mismatch_records->size() == 2);
    if (mismatch_records != nullptr && mismatch_records->size() == 2) {
        for (int index = 0; index < 2; ++index) {
            const Json* channels = mismatch_records->elements()[index].find("channels");
            CHECK(channels != nullptr && channels->size() == 1);
        }
    }
}

KRDBG_TEST(http_state_and_errors_cover_invalid_requests) {
    Scene scene;
    const Response state = scene.get("/v1/state");
    CHECK(state.status == 200);
    Json state_json;
    CHECK(parse_response(state, state_json));
    CHECK(state_json.bool_field("loaded"));
    CHECK(state_json.find("stop") != nullptr);
    CHECK(state_json.find("io") != nullptr);

    const Response bad_mode = scene.post("/v1/step", "{\"mode\":\"bogus\"}");
    CHECK(bad_mode.status == 400);
    const Response bad_timeout = scene.post("/v1/run", "{\"timeoutMs\":0}");
    CHECK(bad_timeout.status == 400);
    const Response bad_json = scene.post("/v1/run", "{");
    CHECK(bad_json.status == 400);
    const Response not_found = scene.get("/v1/nope");
    CHECK(not_found.status == 404);
    const Response pointer = scene.post("/v1/input/pointer",
                                        "{\"space\":\"framebuffer-pixel\"}");
    CHECK(pointer.status == 422);
    const Response input = scene.post("/v1/input", "{\"stream\":\"stdin\",\"text\":\"x\"}");
    CHECK(input.status == 409 || input.status == 200);
}

KRDBG_TEST(http_fault_state_and_stack_use_the_fault_context) {
    Scene scene(std::make_unique<FaultingFakeTarget>());
    const Response step = scene.post("/v1/step", "{\"mode\":\"instruction\"}");
    CHECK(step.status == 200);
    Json state;
    CHECK(parse_response(step, state));
    CHECK(state.string_field("pc") == "0x1234");
    CHECK(state.find("fault") != nullptr);
    if (state.find("fault") != nullptr) {
        const Json& fault = *state.find("fault");
        CHECK(fault.string_field("pc") == "0x1234");
        CHECK(fault.string_field("reason") == "address error");
        CHECK(fault.string_field("address") == "0x77");
        CHECK(fault.find("source") != nullptr);
    }

    const Response stack = scene.get("/v1/stack");
    CHECK(stack.status == 200);
    Json stack_json;
    CHECK(parse_response(stack, stack_json));
    const Json* frames = stack_json.find("frames");
    CHECK(frames != nullptr && frames->size() == 2);
    if (frames != nullptr && frames->size() == 2) {
        CHECK(frames->elements()[0].string_field("pc") == "0x1234");
        CHECK(frames->elements()[1].string_field("pc") == "0x1000");
    }
}
