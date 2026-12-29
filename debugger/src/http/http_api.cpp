#include "http_api.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../dap/dap_json.h"
#include "krdbg/session.h"
#include "krdbg/source_text.h"

namespace krdbg::http::detail {
namespace {

using krdbg::dap::Json;

constexpr long long kDefaultMaxInstructions = 10'000'000;
constexpr long long kMaxInstructionsCap = 100'000'000;
constexpr long long kDefaultTimeoutMs = 10'000;
constexpr long long kMaxTimeoutMs = 60'000;
constexpr std::uint64_t kRunSlice = 100'000;
constexpr long long kDefaultSourceLines = 2000;

std::string trim_copy(std::string_view text) {
    const auto not_space = [](unsigned char ch) { return !std::isspace(ch); };
    const auto begin = std::find_if(text.begin(), text.end(), not_space);
    const auto end = std::find_if(text.rbegin(), text.rend(), not_space).base();
    if (begin >= end) {
        return {};
    }
    return std::string(begin, end);
}

std::string lower_copy(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return result;
}

std::string hex_value(std::uint64_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%llx",
                  static_cast<unsigned long long>(value));
    return buffer;
}

std::string hex_bytes(std::span<const std::uint8_t> bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        out[index * 2] = kDigits[bytes[index] >> 4];
        out[index * 2 + 1] = kDigits[bytes[index] & 0x0F];
    }
    return out;
}

std::string base64_encode(std::span<const std::uint8_t> bytes) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (std::size_t index = 0; index < bytes.size(); index += 3) {
        const std::uint32_t first = bytes[index];
        const std::uint32_t second =
            index + 1 < bytes.size() ? bytes[index + 1] : 0;
        const std::uint32_t third =
            index + 2 < bytes.size() ? bytes[index + 2] : 0;
        const std::uint32_t chunk = (first << 16) | (second << 8) | third;
        out.push_back(kAlphabet[(chunk >> 18) & 0x3F]);
        out.push_back(kAlphabet[(chunk >> 12) & 0x3F]);
        out.push_back(index + 1 < bytes.size() ? kAlphabet[(chunk >> 6) & 0x3F]
                                               : '=');
        out.push_back(index + 2 < bytes.size() ? kAlphabet[chunk & 0x3F] : '=');
    }
    return out;
}

// A JSON string must be valid UTF-8. Guest output is in practice ASCII, but
// the frame rows can contain 16-bit cell codes; encode valid non-ASCII cells
// as UTF-8 and show control/unassigned cells as spaces.
std::string cell_text(std::uint16_t code) {
    if (code == 0 || code < 0x20 || code == 0x7F) {
        return " ";
    }
    if (code < 0x80) {
        return std::string(1, static_cast<char>(code));
    }
    std::string out;
    if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    return out;
}

// Guest text is ASCII today; keep it valid UTF-8 if a future cell code emits
// a byte outside ASCII. Control characters are left for Json's escaper.
std::string safe_io_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text) {
        out.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
    }
    return out;
}

std::string format_register_value(const RegisterDef& definition,
                                  const ScalarValue& value) {
    const unsigned bits = definition.bits == 0 ? 32 : definition.bits;
    std::uint64_t masked = value.bits;
    if (bits < 64) {
        masked &= (std::uint64_t{1} << bits) - 1;
    }
    switch (definition.format) {
    case ValueFormat::Hex: {
        const unsigned digits = (bits + 3) / 4;
        std::string text = hex_value(masked);
        const std::size_t wanted = 2 + digits;
        if (text.size() < wanted) {
            text.insert(2, wanted - text.size(), '0');
        }
        return text;
    }
    case ValueFormat::Signed: {
        long long signed_value = 0;
        if (bits >= 64) {
            signed_value = static_cast<long long>(masked);
        } else {
            const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
            signed_value =
                (masked & sign) != 0
                    ? static_cast<long long>(masked) -
                          static_cast<long long>(std::uint64_t{1} << bits)
                    : static_cast<long long>(masked);
        }
        return std::to_string(signed_value);
    }
    case ValueFormat::Unsigned:
        return std::to_string(masked);
    case ValueFormat::Bool:
        return masked != 0 ? "true" : "false";
    case ValueFormat::Char: {
        const unsigned char ch = static_cast<unsigned char>(masked & 0xFFU);
        if (ch >= 0x20 && ch < 0x7F) {
            return std::string("'") + static_cast<char>(ch) + "'";
        }
        return std::to_string(masked);
    }
    case ValueFormat::Float32: {
        const std::uint32_t raw = static_cast<std::uint32_t>(masked);
        float number = 0.0F;
        std::memcpy(&number, &raw, sizeof(number));
        char buffer[48];
        std::snprintf(buffer, sizeof(buffer), "%.9g",
                      static_cast<double>(number));
        return buffer;
    }
    case ValueFormat::Float64: {
        double number = 0.0;
        std::memcpy(&number, &masked, sizeof(number));
        char buffer[48];
        std::snprintf(buffer, sizeof(buffer), "%.17g", number);
        return buffer;
    }
    }
    return hex_value(masked);
}

std::string register_type_name(const RegisterDef& definition) {
    switch (definition.format) {
    case ValueFormat::Bool: return "bool";
    case ValueFormat::Char: return "char";
    case ValueFormat::Float32: return "float";
    case ValueFormat::Float64: return "double";
    case ValueFormat::Signed: return "int" + std::to_string(definition.bits);
    case ValueFormat::Unsigned: return "uint" + std::to_string(definition.bits);
    case ValueFormat::Hex: return "uint" + std::to_string(definition.bits);
    }
    return "uint32";
}

bool parse_integer_literal(std::string_view text, long long& out) {
    if (text.empty()) {
        return false;
    }
    std::size_t position = 0;
    bool negative = false;
    if (text[position] == '+' || text[position] == '-') {
        negative = text[position] == '-';
        ++position;
    }
    int base = 10;
    if (position + 1 < text.size() && text[position] == '0') {
        const char marker = text[position + 1];
        if (marker == 'x' || marker == 'X') {
            base = 16;
            position += 2;
        } else if (marker == 'b' || marker == 'B') {
            base = 2;
            position += 2;
        }
    }
    if (position >= text.size()) {
        return false;
    }
    std::uint64_t value = 0;
    for (; position < text.size(); ++position) {
        const char ch = text[position];
        unsigned digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<unsigned>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<unsigned>(ch - 'a' + 10);
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<unsigned>(ch - 'A' + 10);
        } else {
            return false;
        }
        if (digit >= static_cast<unsigned>(base)) {
            return false;
        }
        value = value * static_cast<unsigned>(base) + digit;
    }
    out = negative ? -static_cast<long long>(value)
                   : static_cast<long long>(value);
    return true;
}

bool parse_address(std::string_view text, std::uint64_t& out) {
    const std::string trimmed = trim_copy(text);
    if (trimmed.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = std::strtoull(trimmed.c_str(), &end, 0);
    if (end == nullptr || *end != '\0' || errno != 0) {
        return false;
    }
    out = static_cast<std::uint64_t>(value);
    return true;
}

bool address_from_json(const Json& object, std::string_view key,
                       std::uint64_t& out) {
    const Json* value = object.find(key);
    if (value == nullptr) {
        return false;
    }
    if (value->is_string()) {
        return parse_address(value->as_string(), out);
    }
    if (value->is_number()) {
        const long long number = value->as_int(-1);
        if (number < 0) {
            return false;
        }
        out = static_cast<std::uint64_t>(number);
        return true;
    }
    return false;
}

Response json_ok(Json body) {
    Response response;
    response.body = body.dump();
    return response;
}

Response json_error(int status, std::string code, std::string message) {
    Response response;
    response.status = status;
    Json error = Json::object();
    error.set("code", Json::string(std::move(code)));
    error.set("message", Json::string(std::move(message)));
    Json body = Json::object();
    body.set("error", std::move(error));
    response.body = body.dump();
    return response;
}

bool parse_body(const std::string& body, Json& out, Response& error) {
    if (trim_copy(body).empty()) {
        out = Json::object();
        return true;
    }
    std::string message;
    if (!Json::parse(body, out, message) || !out.is_object()) {
        error = json_error(400, "bad_json",
                           "request body is not a JSON object" +
                               (message.empty() ? std::string{} : ": " + message));
        return false;
    }
    return true;
}

std::optional<long long> query_number(
    const std::map<std::string, std::string>& query, std::string_view key) {
    const auto found = query.find(std::string(key));
    if (found == query.end() || found->second.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(found->second.c_str(), &end, 10);
    if (end == nullptr || *end != '\0' || errno != 0) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::uint64_t> query_u64(
    const std::map<std::string, std::string>& query, std::string_view key) {
    const auto found = query.find(std::string(key));
    if (found == query.end() || found->second.empty()) {
        return std::nullopt;
    }
    const std::string trimmed = trim_copy(found->second);
    if (trimmed.empty() || trimmed.front() == '-') {
        return std::nullopt;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = std::strtoull(trimmed.c_str(), &end, 10);
    if (end == nullptr || *end != '\0' || errno != 0) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(value);
}

struct StopInfo {
    std::string kind = "not_loaded";
    std::string message;
    long long elapsed_ms = -1;
    std::optional<FaultInfo> fault;

    StopInfo() = default;
    StopInfo(std::string stop_kind, std::string stop_message,
             long long elapsed, std::optional<FaultInfo> stop_fault = std::nullopt)
        : kind(std::move(stop_kind)), message(std::move(stop_message)),
          elapsed_ms(elapsed), fault(std::move(stop_fault)) {}
};

}  // namespace

struct Api::Impl {
    Impl(DebugSession& debug_session, const ServerConfig& server_config)
        : session(debug_session), config(server_config),
          loaded(config.frontend.preloaded) {
        last_stop.kind = loaded ? "loaded" : "not_loaded";
    }

    DebugSession& session;
    ServerConfig config;
    bool loaded = false;
    std::uint64_t epoch = 0;
    StopInfo last_stop;

    void drain_console() {
        IComPort* port = session.com_port();
        if (port == nullptr) {
            return;
        }
        std::string bytes;
        std::uint8_t byte = 0;
        while (port->read_output(byte)) {
            bytes.push_back(static_cast<char>(byte));
        }
        if (!bytes.empty()) {
            const ExecutionStats stats = session.stats();
            session.io_log().append(DebugIoChannel::Console, bytes,
                                    stats.instructions, session.pc());
        }
    }

    std::optional<std::string> resolve_source_path(const std::string& recorded) const {
        if (recorded.empty()) {
            return std::nullopt;
        }
        std::vector<std::filesystem::path> candidates;
        candidates.emplace_back(recorded);
        for (const std::string& root : config.frontend.source_roots) {
            if (!root.empty()) {
                candidates.emplace_back(std::filesystem::path(root) / recorded);
            }
        }
        for (const std::filesystem::path& candidate : candidates) {
            std::error_code error;
            if (!std::filesystem::is_regular_file(candidate, error) || error) {
                continue;
            }
            const std::filesystem::path canonical =
                std::filesystem::weakly_canonical(candidate, error);
            if (error) {
                return candidate.lexically_normal().string();
            }
            return canonical.string();
        }
        return std::nullopt;
    }

    Json source_json_at(std::uint64_t pc) const {
        const LineInfo* line = session.line_at(pc);
        if (line == nullptr || line->source >= session.info().sources.size()) {
            return Json::null();
        }
        const SourceFile& source = session.info().sources[line->source];
        Json entry = Json::object();
        entry.set("name", Json::string(source.name));
        entry.set("recordedPath", Json::string(source.path));
        const std::optional<std::string> resolved = resolve_source_path(source.path);
        entry.set("path", resolved ? Json::string(*resolved) : Json::null());
        entry.set("line", Json::integer(line->line));
        return entry;
    }

    void set_stop(const StopResult& result, long long elapsed_ms) {
        last_stop.kind = "unknown";
        switch (result.kind) {
        case StopKind::Retired:
            last_stop.kind = result.message == "breakpoint" ? "breakpoint" : "step";
            break;
        case StopKind::Halted: last_stop.kind = "halted"; break;
        case StopKind::Fault: last_stop.kind = "fault"; break;
        case StopKind::Budget: last_stop.kind = "budget"; break;
        case StopKind::Interrupted: last_stop.kind = "interrupted"; break;
        case StopKind::Unresolved: last_stop.kind = "unresolved"; break;
        }
        last_stop.message = result.message;
        last_stop.elapsed_ms = elapsed_ms;
        last_stop.fault = result.fault;
    }

    Json state_json() const {
        Json state = Json::object();
        state.set("loaded", Json::boolean(loaded));
        state.set("halted", Json::boolean(last_stop.kind == "halted"));
        Json stop = Json::object();
        stop.set("kind", Json::string(last_stop.kind));
        stop.set("message", Json::string(last_stop.message));
        if (last_stop.elapsed_ms >= 0) {
            stop.set("elapsedMs", Json::integer(last_stop.elapsed_ms));
        }
        const ExecutionStats stats = session.stats();
        stop.set("instructions",
                 Json::integer(static_cast<long long>(stats.instructions)));
        state.set("stop", std::move(stop));
        const std::uint64_t context_pc =
            last_stop.fault.has_value() ? last_stop.fault->pc : session.pc();
        state.set("pc", Json::string(hex_value(context_pc)));
        state.set("source", source_json_at(context_pc));
        if (last_stop.fault.has_value()) {
            Json fault = Json::object();
            fault.set("pc", Json::string(hex_value(last_stop.fault->pc)));
            fault.set("reason", Json::string(last_stop.fault->reason));
            if (last_stop.fault->has_address) {
                fault.set("address", Json::string(hex_value(last_stop.fault->address)));
            }
            fault.set("source", source_json_at(last_stop.fault->pc));
            state.set("fault", std::move(fault));
        }
        Json stats_json = Json::object();
        stats_json.set("instructions",
                       Json::integer(static_cast<long long>(stats.instructions)));
        stats_json.set("runSeconds", Json::number(stats.run_seconds));
        state.set("stats", std::move(stats_json));
        state.set("breakpoints",
                  Json::integer(static_cast<long long>(session.breakpoints().size())));
        state.set("epoch", Json::integer(static_cast<long long>(epoch)));
        Json io = Json::object();
        for (std::size_t index = 0; index < kDebugIoChannelCount; ++index) {
            const DebugIoChannel channel = static_cast<DebugIoChannel>(index);
            const DebugIoChannelState channel_state = session.io_log().state(channel);
            Json entry = Json::object();
            entry.set("totalBytes", Json::integer(static_cast<long long>(
                                        channel_state.total_bytes)));
            entry.set("droppedBytes",
                      Json::integer(static_cast<long long>(channel_state.dropped_bytes)));
            entry.set("earliestOffset", Json::integer(static_cast<long long>(
                                            channel_state.earliest_offset)));
            entry.set("retainedBytes",
                      Json::integer(static_cast<long long>(channel_state.retained_bytes)));
            io.set(debug_io_channel_name(channel), std::move(entry));
        }
        state.set("io", std::move(io));
        return state;
    }

    Response state_response() const { return json_ok(state_json()); }

    Response info() const {
        Json info = Json::object();
        info.set("apiVersion", Json::string("1"));
        info.set("skillVersion", Json::string("1"));
        info.set("schemaVersion", Json::string("1"));
        info.set("target", Json::string(session.layout().name));
        info.set("loaded", Json::boolean(loaded));
        info.set("viewer", Json::boolean(config.viewer));
        Json capabilities = Json::object();
        Json spaces = Json::array();
        if (loaded && session.text_display() != nullptr) {
            spaces.push(Json::string("text-cell"));
        }
        capabilities.set("pointerSpaces", std::move(spaces));
        capabilities.set("memoryWrite", Json::boolean(config.allow_writes));
        info.set("capabilities", std::move(capabilities));
        Json limits = Json::object();
        limits.set("maxInstructions", Json::integer(kDefaultMaxInstructions));
        limits.set("maxInstructionsCap", Json::integer(kMaxInstructionsCap));
        limits.set("defaultTimeoutMs", Json::integer(kDefaultTimeoutMs));
        limits.set("maxTimeoutMs", Json::integer(kMaxTimeoutMs));
        limits.set("maxBytesPerStream", Json::integer(4096));
        limits.set("maxTotalBytes", Json::integer(16384));
        limits.set("hardTotalBytes", Json::integer(65536));
        limits.set("ioBufferBytesPerChannel", Json::integer(1024 * 1024));
        info.set("limits", std::move(limits));
        return json_ok(std::move(info));
    }

    Response load(const Json& request) {
        const std::string image = request.string_field("image");
        const std::string source = request.string_field("source");
        const std::string project = request.string_field("project");
        dap::LaunchRequest launch_request;
        launch_request.program = image;
        launch_request.source = source;
        launch_request.project = project;
        launch_request.target = request.string_field("target");
        launch_request.source_root = request.string_field("sourceRoot");
        launch_request.stop_at_entry = request.bool_field("stopAtEntry", false);
        dap::LaunchResult result;
        std::string error;
        if (!config.frontend.launch || !config.frontend.launch(launch_request, result, error)) {
            return json_error(400, "load_failed",
                              error.empty() ? "load request failed" : error);
        }
        if (config.frontend.initial_stop) {
            config.frontend.initial_stop();
        }
        loaded = true;
        ++epoch;
        last_stop = StopInfo{"loaded", {}, -1};
        drain_console();
        return state_response();
    }

    Response step(const Json& request) {
        const std::string mode_name = request.string_field("mode", "instruction");
        StepMode mode = StepMode::Instruction;
        if (mode_name == "instruction") mode = StepMode::Instruction;
        else if (mode_name == "instruction_over") mode = StepMode::InstructionOver;
        else if (mode_name == "instruction_out") mode = StepMode::InstructionOut;
        else if (mode_name == "line_in") mode = StepMode::LineIn;
        else if (mode_name == "line_over") mode = StepMode::LineOver;
        else if (mode_name == "line_out") mode = StepMode::LineOut;
        else return json_error(400, "bad_mode", "unknown step mode '" + mode_name + "'");
        const long long count = request.int_field("count", 1);
        if (count < 1 || count > 10000) {
            return json_error(400, "bad_count", "count must be between 1 and 10000");
        }
        const auto start = std::chrono::steady_clock::now();
        StopResult result;
        if (last_stop.kind == "halted") {
            result = StopResult{StopKind::Halted, "target is halted"};
        } else {
            session.resume_over_current_breakpoint();
            for (long long index = 0; index < count; ++index) {
                result = session.step(mode);
                if (result.kind != StopKind::Retired ||
                    result.message == "breakpoint") {
                    break;
                }
            }
        }
        const long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - start)
                                      .count();
        set_stop(result, elapsed);
        drain_console();
        return state_response();
    }

    Response run(const Json& request) {
        if (last_stop.kind == "halted") {
            return json_error(409, "halted", "target is halted; restart first");
        }
        const long long max_instructions =
            request.int_field("maxInstructions", kDefaultMaxInstructions);
        if (max_instructions < 1 || max_instructions > kMaxInstructionsCap) {
            return json_error(400, "bad_maxInstructions",
                              "maxInstructions is outside the supported range");
        }
        const long long timeout_ms =
            request.int_field("timeoutMs", kDefaultTimeoutMs);
        if (timeout_ms < 1 || timeout_ms > kMaxTimeoutMs) {
            return json_error(400, "bad_timeoutMs",
                              "timeoutMs is outside the supported range");
        }
        std::uint64_t until = 0;
        bool has_until = false;
        if (const Json* value = request.find("untilInstruction")) {
            if (!value->is_number() || value->as_int(-1) < 0) {
                return json_error(400, "bad_untilInstruction",
                                  "untilInstruction must be a non-negative integer");
            }
            until = static_cast<std::uint64_t>(value->as_int(0));
            has_until = true;
        }
        const std::uint64_t current = session.stats().instructions;
        if (has_until && until < current) {
            return json_error(409, "past_target",
                              "untilInstruction is before the current instruction count");
        }
        if (has_until && until == current) {
            last_stop = StopInfo{"until_instruction", "untilInstruction target already reached", 0};
            return state_response();
        }
        std::uint64_t remaining = static_cast<std::uint64_t>(max_instructions);
        if (has_until) {
            remaining = std::min(remaining, until - current);
        }
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::milliseconds(timeout_ms);
        session.resume_over_current_breakpoint();
        drain_console();
        StopInfo result_info{"budget", "instruction budget", -1};
        for (;;) {
            if (config.idle_tick) {
                config.idle_tick();
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                result_info = StopInfo{"timeout", "execution time limit reached",
                                       std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - start)
                                           .count()};
                break;
            }
            if (remaining == 0) {
                result_info = StopInfo{"budget", "instruction budget", -1};
                break;
            }
            const std::uint64_t slice = std::min(remaining, kRunSlice);
            const std::uint64_t before = session.stats().instructions;
            const StopResult result = session.run(slice);
            drain_console();
            if (config.idle_tick) {
                config.idle_tick();
            }
            const std::uint64_t after = session.stats().instructions;
            const std::uint64_t executed = after >= before ? after - before : 0;
            remaining = executed >= remaining ? 0 : remaining - executed;
            if (result.kind != StopKind::Budget) {
                set_stop(result, std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - start)
                                     .count());
                return state_response();
            }
            if (has_until && session.stats().instructions >= until) {
                result_info = StopInfo{"until_instruction",
                                       "untilInstruction target reached", -1};
                break;
            }
            if (remaining == 0) {
                result_info = StopInfo{"budget", "instruction budget", -1};
                break;
            }
            if (result.message != "sleep" && executed == 0 &&
                std::chrono::steady_clock::now() >= deadline) {
                result_info = StopInfo{"timeout", "execution time limit reached",
                                       std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - start)
                                           .count()};
                break;
            }
        }
        if (result_info.elapsed_ms < 0) {
            result_info.elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count();
        }
        last_stop = std::move(result_info);
        return state_response();
    }

    Json breakpoint_json(const BreakpointView& view) const {
        Json entry = Json::object();
        entry.set("id", Json::integer(view.id));
        entry.set("enabled", Json::boolean(view.enabled));
        entry.set("hasLine", Json::boolean(view.has_line));
        if (view.has_line) {
            entry.set("file", Json::string(view.file));
            entry.set("line", Json::integer(view.line));
        }
        if (view.address != 0 || !view.has_line) {
            entry.set("address", Json::string(hex_value(view.address)));
        }
        Json addresses = Json::array();
        for (const std::uint64_t address : view.addresses) {
            addresses.push(Json::string(hex_value(address)));
        }
        entry.set("addresses", std::move(addresses));
        return entry;
    }

    Response breakpoints(std::string_view method, const Json& request,
                         const std::map<std::string, std::string>& query) {
        if (method == "GET") {
            Json list = Json::array();
            for (const BreakpointView& view : session.breakpoints()) {
                list.push(breakpoint_json(view));
            }
            Json body = Json::object();
            body.set("breakpoints", std::move(list));
            return json_ok(std::move(body));
        }
        if (method == "POST") {
            BreakpointId id = kInvalidBreakpoint;
            std::uint64_t address = 0;
            if (address_from_json(request, "address", address)) {
                id = session.add_address_breakpoint(address);
            } else {
                const std::string file = request.string_field("file");
                const long long line = request.int_field("line", 0);
                if (line <= 0 || line > 0x7FFFFFFF) {
                    return json_error(400, "bad_breakpoint",
                                      "provide address or a valid file/line");
                }
                std::string source_path = file;
                if (source_path.empty()) {
                    const LineInfo* line_info = session.line_at(session.pc());
                    if (line_info != nullptr &&
                        line_info->source < session.info().sources.size()) {
                        source_path = session.info().sources[line_info->source].path;
                    }
                }
                if (source_path.empty()) {
                    return json_error(400, "bad_breakpoint",
                                      "line breakpoint needs file when not stopped in source");
                }
                if (const SourceFile* source = session.source_for(source_path)) {
                    source_path = source->path;
                }
                id = session.add_line_breakpoint(source_path,
                                                 static_cast<int>(line));
            }
            for (const BreakpointView& view : session.breakpoints()) {
                if (view.id == id) {
                    Json body = Json::object();
                    body.set("breakpoint", breakpoint_json(view));
                    return json_ok(std::move(body));
                }
            }
            return json_error(500, "breakpoint_not_found", "breakpoint was not created");
        }
        if (method == "DELETE") {
            long long id = request.int_field("id", -1);
            if (id < 0) {
                const auto found = query.find("id");
                if (found != query.end()) {
                    char* end = nullptr;
                    errno = 0;
                    id = std::strtoll(found->second.c_str(), &end, 10);
                    if (end == nullptr || *end != '\0' || errno != 0) {
                        id = -1;
                    }
                }
            }
            if (id <= 0 || id > 0xFFFFFFFFLL) {
                return json_error(400, "bad_breakpoint", "breakpoint id is required");
            }
            session.remove_breakpoint(static_cast<BreakpointId>(id));
            Json body = Json::object();
            body.set("removed", Json::integer(id));
            return json_ok(std::move(body));
        }
        return json_error(405, "method_not_allowed", "use GET, POST or DELETE");
    }

    Response stack(const std::map<std::string, std::string>& query) const {
        long long limit = query_number(query, "limit").value_or(64);
        if (limit < 1 || limit > 1024) {
            return json_error(400, "bad_limit", "limit must be between 1 and 1024");
        }
        const std::vector<FrameView> frames = session.call_stack();
        Json list = Json::array();
        for (const FrameView& frame : frames) {
            if (static_cast<long long>(list.size()) >= limit) {
                break;
            }
            Json entry = Json::object();
            entry.set("index", Json::integer(frame.index));
            entry.set("pc", Json::string(hex_value(frame.pc)));
            entry.set("function", Json::string(frame.function));
            entry.set("source", source_json_at(frame.pc));
            list.push(std::move(entry));
        }
        Json body = Json::object();
        body.set("frames", std::move(list));
        body.set("totalFrames", Json::integer(static_cast<long long>(frames.size())));
        return json_ok(std::move(body));
    }

    Json variable_json(const VariableView& variable) const {
        Json entry = Json::object();
        entry.set("name", Json::string(variable.name));
        entry.set("type", Json::string(variable.type_name));
        entry.set("value", Json::string(variable.value.empty() ? "?" : variable.value));
        entry.set("size", Json::integer(variable.size));
        entry.set("children", Json::boolean(variable.has_children));
        entry.set("unavailable", Json::boolean(variable.unavailable));
        if (!variable.location_text.empty()) {
            entry.set("location", Json::string(variable.location_text));
        }
        if (variable.has_storage_address) {
            entry.set("address", Json::string(hex_value(variable.storage_address)));
        }
        if (variable.has_pointer_target) {
            entry.set("pointerTarget", Json::string(hex_value(variable.pointer_target)));
        }
        return entry;
    }

    Response locals_or_globals(const std::map<std::string, std::string>& query,
                               bool globals) const {
        long long frame = query_number(query, "frame").value_or(0);
        if (frame < 0 || frame > 1024) {
            return json_error(400, "bad_frame", "frame must be a non-negative integer");
        }
        const std::vector<VariableView> variables =
            globals ? session.globals()
                    : session.locals(static_cast<int>(frame));
        Json list = Json::array();
        for (const VariableView& variable : variables) {
            list.push(variable_json(variable));
        }
        Json body = Json::object();
        body.set(globals ? "globals" : "locals", std::move(list));
        return json_ok(std::move(body));
    }

    Response registers() const {
        Json list = Json::array();
        const TargetLayout& layout = session.layout();
        for (const RegisterGroup& group : layout.groups) {
            if (group.registers.empty() || group.kind == GroupKind::Matrix) {
                continue;
            }
            for (std::size_t index = 0; index < group.registers.size(); ++index) {
                const RegisterDef& definition = group.registers[index];
                ScalarValue value;
                Json entry = Json::object();
                entry.set("group", Json::string(group.id));
                entry.set("id", Json::string(definition.id));
                entry.set("label", Json::string(definition.label));
                entry.set("bits", Json::integer(definition.bits));
                entry.set("type", Json::string(register_type_name(definition)));
                if (session.read_value(group.id, static_cast<int>(index), value)) {
                    entry.set("value", Json::string(format_register_value(definition, value)));
                    entry.set("raw", Json::string(hex_value(value.bits)));
                } else {
                    entry.set("value", Json::string("?"));
                }
                list.push(std::move(entry));
            }
        }
        Json body = Json::object();
        body.set("registers", std::move(list));
        return json_ok(std::move(body));
    }

    const RegisterDef* find_register(std::string_view name, std::string& group,
                                     int& index) const {
        std::string wanted(name);
        if (!wanted.empty() && wanted.front() == '$') {
            wanted.erase(wanted.begin());
        }
        const std::string lower = lower_copy(wanted);
        const TargetLayout& layout = session.layout();
        for (const RegisterGroup& register_group : layout.groups) {
            if (register_group.registers.empty()) {
                continue;
            }
            for (std::size_t position = 0; position < register_group.registers.size();
                 ++position) {
                const RegisterDef& candidate = register_group.registers[position];
                if (lower_copy(candidate.id) == lower ||
                    lower_copy(candidate.label) == lower) {
                    group = register_group.id;
                    index = static_cast<int>(position);
                    return &candidate;
                }
            }
        }
        return nullptr;
    }

    Response evaluate(const Json& request) {
        const std::string expression = trim_copy(request.string_field("expression"));
        if (expression.empty()) {
            return json_error(400, "bad_expression", "expression is required");
        }
        const long long frame = request.int_field("frame", 0);
        if (frame < 0 || frame > 1024) {
            return json_error(400, "bad_frame", "frame must be a non-negative integer");
        }
        long long literal = 0;
        if (parse_integer_literal(expression, literal)) {
            Json body = Json::object();
            body.set("result", Json::string(std::to_string(literal)));
            body.set("type", Json::string("int"));
            return json_ok(std::move(body));
        }
        std::string group;
        int register_index = 0;
        if (const RegisterDef* definition =
                find_register(expression, group, register_index)) {
            ScalarValue value;
            if (!session.read_value(group, register_index, value)) {
                return json_error(409, "unavailable",
                                  "cannot read register '" + expression + "'");
            }
            Json body = Json::object();
            body.set("result", Json::string(format_register_value(*definition, value)));
            body.set("type", Json::string(register_type_name(*definition)));
            return json_ok(std::move(body));
        }
        std::vector<std::string> parts;
        {
            std::string current;
            for (char ch : expression) {
                if (ch == '.') {
                    parts.push_back(current);
                    current.clear();
                } else {
                    current.push_back(ch);
                }
            }
            parts.push_back(current);
        }
        for (const std::string& part : parts) {
            if (part.empty()) {
                return json_error(400, "bad_expression", "empty member path");
            }
        }
        std::vector<VariableView> variables = session.locals(static_cast<int>(frame));
        std::optional<VariableView> variable;
        for (const VariableView& candidate : variables) {
            if (candidate.name == parts.front()) {
                variable = candidate;
                break;
            }
        }
        if (!variable.has_value()) {
            for (const VariableView& candidate : session.globals()) {
                if (candidate.name == parts.front()) {
                    variable = candidate;
                    break;
                }
            }
        }
        if (!variable.has_value()) {
            return json_error(404, "not_found",
                              "cannot evaluate '" + expression +
                                  "' (integer literals, register names and variable/member names)");
        }
        if (parts.size() == 1) {
            Json body = Json::object();
            body.set("result", Json::string(variable->value.empty() ? "?" : variable->value));
            if (!variable->type_name.empty()) {
                body.set("type", Json::string(variable->type_name));
            }
            return json_ok(std::move(body));
        }
        std::vector<MemberView> members = session.members(*variable);
        std::optional<MemberView> member;
        for (std::size_t part_index = 1; part_index < parts.size(); ++part_index) {
            std::optional<MemberView> next;
            for (const MemberView& candidate : members) {
                if (candidate.name == parts[part_index]) {
                    next = candidate;
                    break;
                }
            }
            if (!next.has_value()) {
                return json_error(404, "not_found",
                                  "member '" + parts[part_index] + "' not found");
            }
            member = next;
            if (part_index + 1 < parts.size()) {
                if (!member->has_children || member->storage.empty()) {
                    return json_error(404, "not_found",
                                      "member has no children");
                }
                members = session.members(*member);
            }
        }
        Json body = Json::object();
        body.set("result", Json::string(member->value.empty() ? "?" : member->value));
        if (!member->type_name.empty()) {
            body.set("type", Json::string(member->type_name));
        }
        return json_ok(std::move(body));
    }

    Response disassemble(const std::map<std::string, std::string>& query) const {
        const auto address_it = query.find("address");
        if (address_it == query.end()) {
            return json_error(400, "bad_address", "address is required");
        }
        std::uint64_t address = 0;
        if (!parse_address(address_it->second, address)) {
            return json_error(400, "bad_address", "address is invalid");
        }
        long long count = query_number(query, "count").value_or(16);
        if (count < 1 || count > 256) {
            return json_error(400, "bad_count", "count must be between 1 and 256");
        }
        Json list = Json::array();
        const unsigned alignment =
            std::max(1u, session.layout().instruction_alignment);
        for (long long index = 0; index < count; ++index) {
            InstructionView view;
            if (!session.disassemble(address, view)) {
                break;
            }
            Json entry = Json::object();
            entry.set("address", Json::string(hex_value(view.address)));
            entry.set("length", Json::integer(view.length));
            entry.set("bytes", Json::string(
                                  hex_bytes(std::span<const std::uint8_t>(
                                      view.bytes.data(),
                                      std::min<std::size_t>(view.length,
                                                            view.bytes.size())))));
            entry.set("mnemonic", Json::string(view.mnemonic));
            entry.set("operands", Json::string(view.operands));
            if (!view.comment.empty()) {
                entry.set("comment", Json::string(view.comment));
            }
            list.push(std::move(entry));
            const std::uint64_t advance =
                view.length != 0 ? view.length : alignment;
            if (view.address + advance <= view.address) {
                break;
            }
            address = view.address + advance;
        }
        Json body = Json::object();
        body.set("instructions", std::move(list));
        return json_ok(std::move(body));
    }

    Response memory_read(const Json& request) const {
        std::uint64_t address = 0;
        if (!address_from_json(request, "address", address)) {
            return json_error(400, "bad_address", "address is required");
        }
        const long long length = request.int_field("length", 64);
        if (length < 1 || length > 4096) {
            return json_error(400, "bad_length", "length must be between 1 and 4096");
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
        if (!session.read_memory(address, std::span<std::uint8_t>(bytes))) {
            return json_error(409, "unreadable", "cannot read that memory range");
        }
        Json body = Json::object();
        body.set("address", Json::string(hex_value(address)));
        body.set("length", Json::integer(length));
        body.set("hex", Json::string(hex_bytes(bytes)));
        return json_ok(std::move(body));
    }

    Response memory_write(const Json& request) {
        if (!config.allow_writes) {
            return json_error(403, "writes_disabled",
                              "memory writes require --http-allow-writes");
        }
        std::uint64_t address = 0;
        if (!address_from_json(request, "address", address)) {
            return json_error(400, "bad_address", "address is required");
        }
        std::vector<std::uint8_t> bytes;
        if (const Json* bytes_json = request.find("bytes"); bytes_json != nullptr &&
            bytes_json->is_array()) {
            for (const Json& item : bytes_json->elements()) {
                if (!item.is_number() || item.as_int(-1) < 0 ||
                    item.as_int(-1) > 255) {
                    return json_error(400, "bad_bytes", "bytes must contain 0..255");
                }
                bytes.push_back(static_cast<std::uint8_t>(item.as_int(0)));
            }
        } else {
            const std::string hex = request.string_field("hex");
            if (hex.empty() || hex.size() % 2 != 0) {
                return json_error(400, "bad_hex", "hex must contain an even number of digits");
            }
            auto digit = [](char ch) -> int {
                if (ch >= '0' && ch <= '9') return ch - '0';
                if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
                if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
                return -1;
            };
            for (std::size_t index = 0; index < hex.size(); index += 2) {
                const int high = digit(hex[index]);
                const int low = digit(hex[index + 1]);
                if (high < 0 || low < 0) {
                    return json_error(400, "bad_hex", "hex contains a non-hex digit");
                }
                bytes.push_back(static_cast<std::uint8_t>((high << 4) | low));
            }
        }
        if (bytes.empty() || bytes.size() > 4096) {
            return json_error(400, "bad_length", "write length must be between 1 and 4096");
        }
        if (!session.write_memory(address, std::span<const std::uint8_t>(bytes))) {
            return json_error(409, "unwritable", "cannot write that memory range");
        }
        Json body = Json::object();
        body.set("written", Json::integer(static_cast<long long>(bytes.size())));
        return json_ok(std::move(body));
    }

    Response source(const std::map<std::string, std::string>& query) const {
        const auto path_it = query.find("path");
        if (path_it == query.end() || path_it->second.empty()) {
            return json_error(400, "bad_path", "path is required");
        }
        std::filesystem::path requested(path_it->second);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(requested, ec) || ec) {
            return json_error(404, "not_found", "source file not found");
        }
        const std::filesystem::path canonical =
            std::filesystem::weakly_canonical(requested, ec);
        const std::filesystem::path checked = ec ? requested : canonical;
        std::optional<std::string> matched;
        for (const SourceFile& source_file : session.info().sources) {
            const std::optional<std::string> resolved =
                resolve_source_path(source_file.path);
            if (!resolved.has_value()) {
                continue;
            }
            std::error_code eq_error;
            if (std::filesystem::equivalent(std::filesystem::path(*resolved),
                                            checked, eq_error) &&
                !eq_error) {
                matched = *resolved;
                break;
            }
        }
        if (!matched.has_value()) {
            return json_error(403, "unknown_source",
                              "path is not a source known to the loaded program");
        }
        std::ifstream input(std::filesystem::path(*matched), std::ios::binary);
        if (!input) {
            return json_error(409, "unreadable", "cannot read that source file");
        }
        std::ostringstream content;
        content << input.rdbuf();
        const std::string text = normalized_source_text(content.str());
        std::vector<std::string> lines;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t newline = text.find('\n', start);
            const std::size_t end = newline == std::string::npos ? text.size() : newline;
            lines.push_back(text.substr(start, end - start));
            if (newline == std::string::npos) {
                break;
            }
            start = newline + 1;
            if (start == text.size()) {
                break;
            }
        }
        const long long total = static_cast<long long>(lines.size());
        long long from = query_number(query, "from").value_or(1);
        long long to = query_number(query, "to").value_or(total);
        if (from < 1) from = 1;
        if (to < from) {
            return json_error(400, "bad_range", "to must not precede from");
        }
        if (total > 0 && to > total) to = total;
        if (from > total) from = total + 1;
        if (to - from + 1 > kDefaultSourceLines) {
            to = from + kDefaultSourceLines - 1;
        }
        std::string selected;
        for (long long line = from; line <= to && line <= total; ++line) {
            selected += lines[static_cast<std::size_t>(line - 1)];
            selected.push_back('\n');
        }
        Json body = Json::object();
        body.set("path", Json::string(*matched));
        body.set("from", Json::integer(from));
        body.set("to", Json::integer(to));
        body.set("lineCount", Json::integer(total));
        body.set("content", Json::string(selected));
        return json_ok(std::move(body));
    }

    Response display() const {
        ITextDisplay* text_display = session.text_display();
        if (text_display == nullptr) {
            return json_error(404, "no_display", "target has no text display");
        }
        TextDisplayView view;
        if (!text_display->frame(view)) {
            return json_error(404, "no_frame", "text display has no frame");
        }
        Json rows = Json::array();
        for (int row = 0; row < view.rows; ++row) {
            std::string line;
            for (int col = 0; col < view.cols; ++col) {
                const std::size_t index =
                    static_cast<std::size_t>(row) * static_cast<std::size_t>(view.cols) +
                    static_cast<std::size_t>(col);
                line += index < view.cells.size() ? cell_text(view.cells[index].code)
                                                  : std::string(" ");
            }
            rows.push(Json::string(std::move(line)));
        }
        Json cursor = Json::object();
        cursor.set("row", Json::integer(view.cursor.row));
        cursor.set("col", Json::integer(view.cursor.col));
        cursor.set("visible", Json::boolean(view.cursor.visible));
        Json body = Json::object();
        body.set("rows", Json::integer(view.rows));
        body.set("cols", Json::integer(view.cols));
        body.set("cursor", std::move(cursor));
        body.set("text", std::move(rows));
        return json_ok(std::move(body));
    }

    Response framebuffer() const {
        const IVideoSource* video = session.video();
        if (video == nullptr) {
            return json_error(404, "no_framebuffer", "target has no framebuffer view");
        }
        FramebufferView frame;
        if (!video->frame(frame)) {
            return json_error(404, "no_frame", "target has no committed frame");
        }
        if (frame.width < 0 || frame.height < 0 || frame.stride < 0 ||
            static_cast<std::size_t>(frame.stride) >
                frame.pixels.size() / static_cast<std::size_t>(std::max(1, frame.height))) {
            return json_error(409, "bad_frame", "framebuffer geometry is invalid");
        }
        Json body = Json::object();
        body.set("width", Json::integer(frame.width));
        body.set("height", Json::integer(frame.height));
        body.set("stride", Json::integer(frame.stride));
        body.set("frameNumber",
                 Json::integer(static_cast<long long>(frame.frame_number)));
        body.set("format", Json::string("xrgb8888"));
        body.set("pixelsBase64", Json::string(base64_encode(frame.pixels)));
        return json_ok(std::move(body));
    }

    Response input(const Json& request) {
        const std::string stream = request.string_field("stream", "stdin");
        const std::string text = request.string_field("text");
        const bool eof = request.bool_field("eof", false);
        if (stream == "stdin") {
            ITextDisplay* display = session.text_display();
            if (display == nullptr) {
                return json_error(409, "no_display", "target has no text display");
            }
            bool accepted = true;
            if (!text.empty()) {
                accepted = display->send_text(text);
                if (accepted) {
                    const ExecutionStats stats = session.stats();
                    session.io_log().append(DebugIoChannel::Stdin, text,
                                            stats.instructions, session.pc());
                }
            }
            if (eof) {
                accepted = display->close_input() && accepted;
            }
            if (!text.empty() || eof) {
                Json body = Json::object();
                body.set("accepted", Json::boolean(accepted));
                body.set("stream", Json::string(stream));
                body.set("bytes", Json::integer(static_cast<long long>(text.size())));
                body.set("eof", Json::boolean(eof));
                return json_ok(std::move(body));
            }
            return json_error(400, "empty_input", "provide text and/or eof");
        }
        if (stream == "console-in") {
            IComPort* port = session.com_port();
            if (port == nullptr) {
                return json_error(409, "no_console", "target has no console port");
            }
            if (eof) {
                return json_error(400, "no_eof", "console input has no end-of-input signal");
            }
            long long accepted = 0;
            for (unsigned char byte : text) {
                if (!port->write_input(static_cast<std::uint8_t>(byte))) {
                    return json_error(409, "console_input_full",
                                      "console input buffer is full after " +
                                          std::to_string(accepted) + " bytes");
                }
                session.io_log().append(DebugIoChannel::ConsoleIn,
                                        std::string_view(reinterpret_cast<const char*>(&byte), 1),
                                        session.stats().instructions, session.pc());
                ++accepted;
            }
            if (accepted == 0) {
                return json_error(400, "empty_input", "provide text");
            }
            Json body = Json::object();
            body.set("accepted", Json::boolean(true));
            body.set("stream", Json::string(stream));
            body.set("bytes", Json::integer(accepted));
            return json_ok(std::move(body));
        }
        return json_error(400, "bad_stream", "stream must be stdin or console-in");
    }

    Response pointer(const Json& request) {
        const std::string space = request.string_field("space", "text-cell");
        if (space != "text-cell") {
            return json_error(422, "unsupported_pointer_space",
                              "only text-cell pointer input is available");
        }
        ITextDisplay* display = session.text_display();
        if (display == nullptr) {
            return json_error(409, "no_display", "target has no text display");
        }
        const std::string action = request.string_field("action", "click");
        if (action != "click" && action != "down" && action != "up") {
            return json_error(400, "bad_pointer_action",
                              "action must be click, down or up");
        }
        const long long row = request.int_field("row", -1);
        const long long col = request.int_field("col", -1);
        if (row < 0 || col < 0 || row > 0xFFFF || col > 0xFFFF) {
            return json_error(400, "bad_pointer_position",
                              "row and col must be non-negative cell coordinates");
        }
        TextDisplayView view;
        if (!display->frame(view)) {
            return json_error(409, "no_frame", "text display has no frame");
        }
        if (row >= view.rows || col >= view.cols) {
            return json_error(400, "pointer_outside_grid",
                              "pointer position is outside the current text grid");
        }
        std::uint16_t mask = 0;
        if (action != "up") {
            const std::string button = request.string_field("button", "left");
            if (button == "left") mask = 1;
            else if (button == "right") mask = 2;
            else if (button == "middle") mask = 4;
            else return json_error(400, "bad_button",
                                   "button must be left, right or middle");
        }
        const bool ok = action == "up"
                            ? display->send_click(static_cast<int>(row),
                                                  static_cast<int>(col), 0)
                            : (action == "down"
                                   ? display->send_click(static_cast<int>(row),
                                                         static_cast<int>(col), mask)
                                   : (display->send_click(static_cast<int>(row),
                                                          static_cast<int>(col), mask) &&
                                      display->send_click(static_cast<int>(row),
                                                          static_cast<int>(col), 0)));
        if (!ok) {
            return json_error(409, "pointer_rejected", "target rejected the pointer event");
        }
        Json body = Json::object();
        body.set("accepted", Json::boolean(true));
        body.set("space", Json::string(space));
        body.set("action", Json::string(action));
        body.set("row", Json::integer(row));
        body.set("col", Json::integer(col));
        return json_ok(std::move(body));
    }

    Response restart() {
        std::string error;
        if (!session.restart(error)) {
            return json_error(409, "restart_failed",
                              error.empty() ? "restart failed" : error);
        }
        ++epoch;
        last_stop = StopInfo{"restarted", {}, -1};
        return state_response();
    }

    Response skills_index() const {
        Json index = Json::object();
        index.set("version", Json::string("1"));
        Json skills = Json::array();
        auto add = [&](const char* id, const char* title, const char* summary) {
            Json entry = Json::object();
            entry.set("id", Json::string(id));
            entry.set("title", Json::string(title));
            entry.set("summary", Json::string(summary));
            entry.set("href", Json::string(std::string("/v1/skills/") + id));
            skills.push(std::move(entry));
        };
        add("debugging", "Debugging KR VMs over HTTP",
            "Start, run, step, break, inspect, read sources and click text UI.");
        add("io-and-replay", "I/O streams, limits and instruction replay",
            "Channels, cursors, tail, range, limits, timeouts and replay.");
        index.set("skills", std::move(skills));
        return json_ok(std::move(index));
    }

    Response skill(std::string_view id) const {
        static constexpr const char* kDebugging = R"MD(# Debugging KR VMs over HTTP

Use JSON over loopback HTTP with the bearer token from the ready line. One
request changes or reads one DebugSession; do not parallelize requests.

## Basic loop

1. `GET /v1/info` for capabilities and limits.
2. `POST /v1/load` with `{ "image": "path" }` (or `source`, `project`, `target`,
   `sourceRoot`). Loading stops at main unless `stopAtEntry:true`.
3. `GET /v1/state` to read `stop.kind`, `pc`, `source` and instruction stats.
   On `stop.kind:"fault"`, top-level `pc`/`source` name the faulting
   instruction and `fault` adds `reason`, optional `address` and its source;
   `/v1/stack` returns the fault-time frames.
4. Set breakpoints: `POST /v1/breakpoints` with `{ "file": "... ", "line": 12 }`
   or `{ "address": "0x1234" }`. `file` may be the absolute `source.path`
   reported in stack frames.
5. `POST /v1/run` with `{ "maxInstructions": 1000000, "timeoutMs": 1000 }`.
   Read the returned state. `stop.kind` is `breakpoint`, `step`, `halted`,
   `fault`, `budget`, `timeout`, `interrupted` or `unresolved`.
6. Inspect with `/v1/stack`, `/v1/locals?frame=0`, `/v1/globals`,
   `/v1/registers`, `/v1/evaluate`, `/v1/disassemble`, `/v1/memory/read`.
7. Continue with `/v1/run` or `/v1/step` (`mode`: instruction, instruction_over,
   instruction_out, line_in, line_over, line_out).

`timeout` is a normal stopped state: the guest is frozen at an instruction
boundary and can be stepped or run again. `halted` needs `/v1/restart`.
`/v1/state` is the settled state; a request sent during a run waits for the run
to finish. There is no live HTTP state polling yet.

## Source and diagnostics

Stack frames include `source.path`, an absolute path known to the loaded
program. `GET /v1/source?path=<that path>&from=1&to=200` returns the source
range. Recorded paths and unresolved source metadata are returned separately.

## Display and pointer

`GET /v1/display` returns the current text grid. For text UI cells,
`POST /v1/input/pointer` with:

```json
{"space":"text-cell","action":"click","row":10,"col":20,"button":"left"}
```

Rows and columns are 0-based absolute screen cells. `action` may also be `down`
or `up`; `click` is a down then up. There is no text-display mouse-move event.
Framebuffer pointer input is not available. The viewer, when present, is
output-only; it never forwards input.

## Avoid context blowup

`/v1/io` defaults to line mode: records run through a newline or to 128 bytes,
and mirrored stdout/stderr/display lines collapse to one `channels` array.
Each line record carries first-byte `instructions`/`pc` and last-byte
`lastInstructions`/`lastPc`; use `mode=events` (or `verbose=1`) only when
exact per-byte events are needed.
The request still returns at most 4096 bytes per stream and 16384 bytes total
by default, with explicit truncation and cursors. Use
`/v1/io?tailBytes=4096` for recent output, `range` for a region, and cursor
fields to continue. Do not request megabytes. Read the `io-and-replay` skill
for the full channel and sizing rules.
)MD";
        static constexpr const char* kIo = R"MD(# I/O streams, replay and limits

The HTTP session tees every guest stream at all times; there is no enable
step. Output channels are `stdout`, `stderr`, `display`, `console`; input
channels are `stdin` and `console-in`.

`stdout` and `stderr` are the logical C standard streams. `display` is every
byte reaching the text-display device. With the default routing a printf
appears on **both** `stdout` and `display`; a direct `display_putc` or
`display_puts` call appears on `display` only. `console` is the separate
serial/COM port. This duplication is intentional.

## Reading output

Read one, several or all channels with `GET /v1/io`. Per-channel byte offsets
are canonical; `epoch` increments and offsets reset on load/restart.
`mode=lines` is the default; `mode=events` (or `verbose=1`) returns the exact
per-character event stream.

- New output: `GET /v1/io?channels=stdout,stderr&cursor.stdout=120&cursor.stderr=7`.
  The client keeps the `next` cursor map. Reading only `stderr` does not advance
  `stdout` or `display`.
- Recent output: `GET /v1/io?channels=stdout,stderr&tailBytes=4096`.
- Specific bytes: `GET /v1/io?channels=stdout&rangeStart=4096&rangeStop=8192`
  (single channel, half-open range, stateless).

In line mode each item in `events` has `seq`, a `channels` array, `text`, and
the first byte's `instructions` and `pc`, plus the last returned byte's
`lastInstructions` and `lastPc`. The last fields are always present and follow
the bytes actually returned by the response, including caps and cut fragments.
Lines run through `\n` or to 128 bytes, whichever comes first; a trailing
fragment is emitted at the end of the read window. Cursor, tail and range
boundaries are byte-exact and may cut a line. Mirrored stdout/display or
stderr/display chunks collapse into one record only when text and every byte's
attribution match; other coincidences stay separate. Use the returned `next`
map; merged line records intentionally have no single `offset`.

In event mode each event carries `seq`, `channel`, `offset`, `text`,
`instructions` and `pc`. `instructions` is the same session-relative
retired-instruction count used by `/v1/state`; it counts instructions retired
before the instruction that emitted the event. To replay an error, restart,
call `POST /v1/run` with `{ "untilInstruction": <instructions> }`, then
single-step at `pc`.

## Caps and retention

Each channel keeps the last 1 MiB. Older bytes are dropped and reported in
`dropped`/`earliestOffset`. A request returns at most 4096 bytes per stream and
at most 16384 bytes total by default; the hard total is 65536. Exceeding a
limit truncates at a safe byte boundary (and can split a line) and reports
`truncated`, `hasMore` and updated `next` cursors. A merged line counts once
against `maxTotalBytes` but consumes bytes from each named channel's budget
and cursor. `run`, `step` and `state` return only compact I/O watermarks, not
all pending output; call `/v1/io` explicitly.
)MD";
        Response response;
        if (id == "debugging") {
            response.content_type = "text/markdown; charset=utf-8";
            response.body = kDebugging;
            return response;
        }
        if (id == "io-and-replay") {
            response.content_type = "text/markdown; charset=utf-8";
            response.body = kIo;
            return response;
        }
        return json_error(404, "unknown_skill", "unknown skill '" +
                                                       std::string(id) + "'");
    }

    Response schema() const {
        static constexpr const char* kSchema = R"JSON({
  "openapi": "3.1.0",
  "info": {"title": "KR debug HTTP API", "version": "1"},
  "servers": [{"url": "http://127.0.0.1:"}],
  "components": {"securitySchemes": {"bearer": {"type": "http", "scheme": "bearer"}}},
  "security": [{"bearer": []}],
  "paths": {
    "/v1/info": {"get": {"summary": "Capabilities and limits"}},
    "/v1/load": {"post": {"summary": "Load image, source or project"}},
    "/v1/state": {"get": {"summary": "Settled debug state"}},
    "/v1/step": {"post": {"summary": "Step instruction or source line"}},
    "/v1/run": {"post": {"summary": "Run with instruction, timeout and untilInstruction limits"}},
    "/v1/breakpoints": {"get": {}, "post": {}, "delete": {}},
    "/v1/stack": {"get": {}}, "/v1/locals": {"get": {}}, "/v1/globals": {"get": {}},
    "/v1/registers": {"get": {}}, "/v1/evaluate": {"post": {}},
    "/v1/disassemble": {"get": {}}, "/v1/memory/read": {"post": {}},
    "/v1/memory/write": {"post": {}}, "/v1/restart": {"post": {}},
    "/v1/source": {"get": {}}, "/v1/display": {"get": {}},
    "/v1/framebuffer": {"get": {}}, "/v1/input": {"post": {}},
    "/v1/input/pointer": {"post": {}}, "/v1/io": {"get": {}},
    "/v1/skills": {"get": {}}, "/v1/skills/{id}": {"get": {}},
    "/v1/schema": {"get": {}}
  }
})JSON";
        Response response;
        response.content_type = "application/json; charset=utf-8";
        response.body = kSchema;
        return response;
    }

    Response io(const std::map<std::string, std::string>& query) {
        drain_console();
        constexpr std::uint64_t kHardTotalBytes = 65536;
        enum class IoView { Lines, Events };
        IoView view = IoView::Lines;
        if (const auto mode_it = query.find("mode"); mode_it != query.end()) {
            if (mode_it->second == "lines") {
                view = IoView::Lines;
            } else if (mode_it->second == "events") {
                view = IoView::Events;
            } else {
                return json_error(400, "bad_mode",
                                  "mode must be lines or events");
            }
        } else if (const auto verbose_it = query.find("verbose");
                   verbose_it != query.end()) {
            if (verbose_it->second == "1" || verbose_it->second == "true") {
                view = IoView::Events;
            } else if (verbose_it->second == "0" ||
                       verbose_it->second == "false") {
                view = IoView::Lines;
            } else {
                return json_error(400, "bad_mode",
                                  "verbose must be 0 or 1");
            }
        }
        std::vector<DebugIoChannel> requested;
        const auto channels_it = query.find("channels");
        if (channels_it != query.end()) {
            if (channels_it->second.empty()) {
                return json_error(400, "bad_channels", "channels must not be empty");
            }
            std::string_view text = channels_it->second;
            while (!text.empty()) {
                const std::size_t comma = text.find(',');
                const std::string_view name = text.substr(0, comma);
                text = comma == std::string_view::npos ? std::string_view{}
                                                       : text.substr(comma + 1);
                if (name.empty()) {
                    return json_error(400, "bad_channels", "empty channel name");
                }
                DebugIoChannel channel = DebugIoChannel::Stdout;
                if (!parse_debug_io_channel(name, channel)) {
                    return json_error(400, "bad_channels",
                                      "unknown I/O channel '" + std::string(name) + "'");
                }
                if (std::find(requested.begin(), requested.end(), channel) !=
                    requested.end()) {
                    return json_error(400, "bad_channels",
                                      "duplicate I/O channel '" + std::string(name) + "'");
                }
                requested.push_back(channel);
            }
        } else {
            for (std::size_t index = 0; index < kDebugIoChannelCount; ++index) {
                requested.push_back(static_cast<DebugIoChannel>(index));
            }
        }
        const bool has_range = query.find("rangeStart") != query.end() ||
                               query.find("rangeStop") != query.end();
        const bool has_tail = query.find("tailBytes") != query.end();
        const bool has_cursor = std::any_of(
            query.begin(), query.end(), [](const auto& entry) {
                return entry.first.rfind("cursor.", 0) == 0;
            });
        if (has_range && (has_tail || has_cursor)) {
            return json_error(400, "bad_io_mode",
                              "rangeStart/rangeStop cannot be combined with cursor or tail");
        }
        if (has_tail && has_cursor) {
            return json_error(400, "bad_io_mode",
                              "tailBytes cannot be combined with cursor fields");
        }
        if (has_range && requested.size() != 1) {
            return json_error(400, "bad_io_mode",
                              "rangeStart/rangeStop require exactly one channel");
        }
        auto read_limit = [&](const char* name, std::uint64_t fallback,
                              std::uint64_t& out) -> bool {
            const auto found = query.find(name);
            if (found == query.end()) {
                out = fallback;
                return true;
            }
            const std::optional<std::uint64_t> value = query_u64(query, name);
            if (!value.has_value() || *value == 0 || *value > kHardTotalBytes) {
                return false;
            }
            out = *value;
            return true;
        };
        std::uint64_t max_per_stream = 0;
        std::uint64_t max_total = 0;
        if (!read_limit("maxBytesPerStream", 4096, max_per_stream) ||
            !read_limit("maxTotalBytes", 16384, max_total)) {
            return json_error(400, "bad_limit",
                              "byte limits must be between 1 and 65536");
        }
        std::array<std::uint64_t, kDebugIoChannelCount> cursor{};
        for (const auto& entry : query) {
            if (entry.first.rfind("cursor.", 0) != 0) {
                continue;
            }
            DebugIoChannel channel = DebugIoChannel::Stdout;
            if (!parse_debug_io_channel(
                    std::string_view(entry.first).substr(std::string_view("cursor.").size()),
                    channel)) {
                return json_error(400, "bad_cursor",
                                  "unknown cursor channel '" + entry.first + "'");
            }
            std::optional<std::uint64_t> value = query_u64(query, entry.first);
            if (!value.has_value()) {
                return json_error(400, "bad_cursor",
                                  "cursor values must be non-negative integers");
            }
            cursor[static_cast<std::size_t>(channel)] = *value;
        }
        std::uint64_t range_start = 0;
        std::uint64_t range_stop = 0;
        std::optional<std::uint64_t> tail_bytes;
        if (has_range) {
            const std::optional<std::uint64_t> start = query_u64(query, "rangeStart");
            const std::optional<std::uint64_t> stop = query_u64(query, "rangeStop");
            if (!start.has_value() || !stop.has_value() || *start > *stop) {
                return json_error(400, "bad_range",
                                  "rangeStart and rangeStop must be ordered non-negative integers");
            }
            range_start = *start;
            range_stop = *stop;
        }
        if (has_tail) {
            const std::optional<std::uint64_t> value = query_u64(query, "tailBytes");
            if (!value.has_value()) {
                return json_error(400, "bad_tail", "tailBytes must be a non-negative integer");
            }
            tail_bytes = *value;
        }

        struct Plan {
            bool selected = false;
            std::uint64_t start = 0;
            std::uint64_t end = 0;
            bool truncated_from_start = false;
        };
        std::array<Plan, kDebugIoChannelCount> plans{};
        for (const DebugIoChannel channel : requested) {
            const std::size_t index = static_cast<std::size_t>(channel);
            const DebugIoChannelState state = session.io_log().state(channel);
            Plan plan;
            plan.selected = true;
            if (has_range) {
                plan.start = std::max(range_start, state.earliest_offset);
                plan.end = std::min(range_stop, state.total_bytes);
                plan.truncated_from_start = range_start < state.earliest_offset;
                if (plan.start > plan.end) {
                    plan.start = plan.end;
                }
            } else if (has_tail) {
                plan.end = state.total_bytes;
                const std::uint64_t tail = *tail_bytes;
                plan.start = state.total_bytes > tail ? state.total_bytes - tail : 0;
                if (plan.start < state.earliest_offset) {
                    plan.start = state.earliest_offset;
                }
            } else {
                const std::uint64_t wanted = cursor[index];
                plan.truncated_from_start = wanted < state.earliest_offset;
                plan.start = std::max(wanted, state.earliest_offset);
                if (plan.start > state.total_bytes) {
                    plan.start = state.total_bytes;
                }
                plan.end = state.total_bytes;
            }
            plans[index] = plan;
        }

        struct Candidate {
            std::uint64_t seq = 0;
            DebugIoChannel channel = DebugIoChannel::Stdout;
            std::uint64_t offset = 0;
            std::uint64_t instructions = 0;
            std::uint64_t pc = 0;
            std::string text;
        };
        std::vector<Candidate> candidates;
        for (const DebugIoChannel channel : requested) {
            const Plan& plan = plans[static_cast<std::size_t>(channel)];
            if (plan.start >= plan.end) {
                continue;
            }
            for (const DebugIoEvent& event : session.io_log().events(channel)) {
                const std::uint64_t event_start = event.offset;
                const std::uint64_t event_end = event.offset + event.text.size();
                if (event_end <= plan.start || event_start >= plan.end) {
                    continue;
                }
                const std::uint64_t begin = std::max(event_start, plan.start);
                const std::uint64_t finish = std::min(event_end, plan.end);
                if (finish <= begin) {
                    continue;
                }
                Candidate candidate;
                candidate.seq = event.seq;
                candidate.channel = channel;
                candidate.offset = begin;
                candidate.instructions = event.instructions;
                candidate.pc = event.pc;
                candidate.text =
                    event.text.substr(static_cast<std::size_t>(begin - event_start),
                                      static_cast<std::size_t>(finish - begin));
                candidates.push_back(std::move(candidate));
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& left, const Candidate& right) {
                      return left.seq < right.seq;
                  });

        std::array<std::uint64_t, kDebugIoChannelCount> remaining{};
        std::array<std::uint64_t, kDebugIoChannelCount> next{};
        for (const DebugIoChannel channel : requested) {
            const std::size_t index = static_cast<std::size_t>(channel);
            remaining[index] = max_per_stream;
            next[index] = plans[index].start;
        }
        std::uint64_t total_remaining = max_total;
        Json events = Json::array();
        if (view == IoView::Events) {
            for (const Candidate& candidate : candidates) {
                if (total_remaining == 0) {
                    break;
                }
                const std::size_t index =
                    static_cast<std::size_t>(candidate.channel);
                if (remaining[index] == 0) {
                    continue;
                }
                const std::uint64_t take = std::min<std::uint64_t>(
                    candidate.text.size(),
                    std::min(remaining[index], total_remaining));
                if (take == 0) {
                    continue;
                }
                Json event = Json::object();
                event.set("seq",
                          Json::integer(static_cast<long long>(candidate.seq)));
                event.set("channel",
                          Json::string(debug_io_channel_name(candidate.channel)));
                event.set("offset",
                          Json::integer(static_cast<long long>(candidate.offset)));
                event.set("text", Json::string(safe_io_text(
                                         std::string_view(candidate.text).substr(0, take))));
                event.set("instructions",
                          Json::integer(static_cast<long long>(candidate.instructions)));
                event.set("pc", Json::string(hex_value(candidate.pc)));
                events.push(std::move(event));
                next[index] = candidate.offset + take;
                remaining[index] -= take;
                total_remaining -= take;
                if (take < candidate.text.size()) {
                    remaining[index] = 0;
                }
            }
        } else {
            constexpr std::size_t kLineLimit = 128;
            struct ByteAttribution {
                std::uint64_t instructions = 0;
                std::uint64_t pc = 0;
                bool operator==(const ByteAttribution&) const = default;
            };
            struct LineChunk {
                std::uint64_t seq = 0;
                DebugIoChannel channel = DebugIoChannel::Stdout;
                std::uint64_t start = 0;
                std::uint64_t end = 0;
                std::vector<ByteAttribution> attribution;
                std::string text;
            };
            std::vector<LineChunk> chunks;
            for (const DebugIoChannel channel : requested) {
                LineChunk current;
                const auto flush = [&]() {
                    if (current.text.empty()) {
                        return;
                    }
                    current.end = current.start + current.text.size();
                    chunks.push_back(std::move(current));
                    current = LineChunk{};
                };
                for (const Candidate& candidate : candidates) {
                    if (candidate.channel != channel) {
                        continue;
                    }
                    for (std::size_t byte = 0; byte < candidate.text.size(); ++byte) {
                        if (current.text.empty()) {
                            current.channel = channel;
                            current.seq = candidate.seq;
                            current.start = candidate.offset + byte;
                        }
                        current.text.push_back(candidate.text[byte]);
                        current.attribution.push_back(ByteAttribution{
                            candidate.instructions, candidate.pc});
                        if (candidate.text[byte] == '\n' ||
                            current.text.size() == kLineLimit) {
                            flush();
                        }
                    }
                }
                flush();
            }
            std::sort(chunks.begin(), chunks.end(),
                      [](const LineChunk& left, const LineChunk& right) {
                          if (left.seq != right.seq) {
                              return left.seq < right.seq;
                          }
                          if (left.channel != right.channel) {
                              return static_cast<int>(left.channel) <
                                     static_cast<int>(right.channel);
                          }
                          return left.start < right.start;
                      });

            struct LineGroup {
                std::uint64_t seq = 0;
                std::vector<ByteAttribution> attribution;
                std::string text;
                std::vector<DebugIoChannel> channels;
                std::array<std::uint64_t, kDebugIoChannelCount> starts{};
            };
            std::vector<LineGroup> lines;
            std::vector<bool> used(chunks.size(), false);
            const auto mirror_channel = [](DebugIoChannel channel) {
                return channel == DebugIoChannel::Stdout ||
                       channel == DebugIoChannel::Stderr ||
                       channel == DebugIoChannel::Display;
            };
            for (std::size_t index = 0; index < chunks.size(); ++index) {
                if (used[index]) {
                    continue;
                }
                std::vector<std::size_t> members{index};
                std::vector<DebugIoChannel> group_channels{chunks[index].channel};
                if (mirror_channel(chunks[index].channel)) {
                    for (std::size_t other = index + 1; other < chunks.size();
                         ++other) {
                        if (used[other] || !mirror_channel(chunks[other].channel)) {
                            continue;
                        }
                        if (std::find(group_channels.begin(), group_channels.end(),
                                      chunks[other].channel) != group_channels.end()) {
                            continue;
                        }
                        const bool same =
                            chunks[other].text == chunks[index].text &&
                            chunks[other].attribution ==
                                chunks[index].attribution;
                        if (!same) {
                            continue;
                        }
                        members.push_back(other);
                        group_channels.push_back(chunks[other].channel);
                    }
                }
                const bool has_display =
                    std::find(group_channels.begin(), group_channels.end(),
                              DebugIoChannel::Display) != group_channels.end();
                const bool has_mirror =
                    std::find(group_channels.begin(), group_channels.end(),
                              DebugIoChannel::Stdout) != group_channels.end() ||
                    std::find(group_channels.begin(), group_channels.end(),
                              DebugIoChannel::Stderr) != group_channels.end();
                if (members.size() < 2 || !has_display || !has_mirror) {
                    members.assign(1, index);
                    group_channels.assign(1, chunks[index].channel);
                }
                LineGroup line;
                line.seq = chunks[index].seq;
                line.attribution = chunks[index].attribution;
                line.text = chunks[index].text;
                for (const std::size_t member : members) {
                    used[member] = true;
                    line.channels.push_back(chunks[member].channel);
                    line.starts[static_cast<std::size_t>(chunks[member].channel)] =
                        chunks[member].start;
                }
                std::sort(line.channels.begin(), line.channels.end(),
                          [](DebugIoChannel left, DebugIoChannel right) {
                              return static_cast<int>(left) <
                                     static_cast<int>(right);
                          });
                lines.push_back(std::move(line));
            }
            for (const LineGroup& line : lines) {
                if (total_remaining == 0) {
                    break;
                }
                std::uint64_t take = line.text.size();
                bool exhausted = false;
                for (const DebugIoChannel channel : line.channels) {
                    const std::uint64_t available =
                        remaining[static_cast<std::size_t>(channel)];
                    if (available == 0) {
                        exhausted = true;
                        break;
                    }
                    take = std::min(take, available);
                }
                if (exhausted) {
                    continue;
                }
                take = std::min(take, total_remaining);
                if (take == 0) {
                    break;
                }
                Json entry = Json::object();
                entry.set("seq", Json::integer(static_cast<long long>(line.seq)));
                Json channel_list = Json::array();
                for (const DebugIoChannel channel : line.channels) {
                    channel_list.push(
                        Json::string(debug_io_channel_name(channel)));
                }
                entry.set("channels", std::move(channel_list));
                entry.set("text", Json::string(safe_io_text(
                                         std::string_view(line.text).substr(0, take))));
                const ByteAttribution& first = line.attribution.front();
                const ByteAttribution& last =
                    line.attribution[static_cast<std::size_t>(take - 1)];
                entry.set("instructions",
                          Json::integer(static_cast<long long>(first.instructions)));
                entry.set("pc", Json::string(hex_value(first.pc)));
                entry.set("lastInstructions",
                          Json::integer(static_cast<long long>(last.instructions)));
                entry.set("lastPc", Json::string(hex_value(last.pc)));
                events.push(std::move(entry));
                for (const DebugIoChannel channel : line.channels) {
                    const std::size_t channel_index =
                        static_cast<std::size_t>(channel);
                    next[channel_index] = line.starts[channel_index] + take;
                    remaining[channel_index] -= take;
                }
                total_remaining -= take;
                if (take < line.text.size()) {
                    break;
                }
            }
        }
        Json next_json = Json::object();
        Json has_more = Json::object();
        Json dropped = Json::object();
        Json earliest = Json::object();
        Json total_bytes = Json::object();
        bool truncated = false;
        for (const DebugIoChannel channel : requested) {
            const std::size_t index = static_cast<std::size_t>(channel);
            const DebugIoChannelState state = session.io_log().state(channel);
            const char* name = debug_io_channel_name(channel);
            next_json.set(name, Json::integer(static_cast<long long>(next[index])));
            const bool more = next[index] < plans[index].end;
            has_more.set(name, Json::boolean(more));
            dropped.set(name, Json::integer(static_cast<long long>(state.dropped_bytes)));
            earliest.set(name,
                         Json::integer(static_cast<long long>(state.earliest_offset)));
            total_bytes.set(name,
                            Json::integer(static_cast<long long>(state.total_bytes)));
            truncated = truncated || more || plans[index].truncated_from_start;
        }
        Json body = Json::object();
        body.set("epoch", Json::integer(static_cast<long long>(epoch)));
        body.set("mode", Json::string(view == IoView::Events ? "events" : "lines"));
        body.set("events", std::move(events));
        body.set("next", std::move(next_json));
        body.set("hasMore", std::move(has_more));
        body.set("dropped", std::move(dropped));
        body.set("earliestOffset", std::move(earliest));
        body.set("totalBytes", std::move(total_bytes));
        body.set("truncated", Json::boolean(truncated));
        if (has_range) {
            const std::size_t index = static_cast<std::size_t>(requested.front());
            body.set("rangeStart", Json::integer(static_cast<long long>(range_start)));
            body.set("rangeStop", Json::integer(static_cast<long long>(range_stop)));
            body.set("availableEnd",
                     Json::integer(static_cast<long long>(
                         session.io_log().state(requested.front()).total_bytes)));
            body.set("firstAvailableOffset",
                     Json::integer(static_cast<long long>(
                         session.io_log().state(requested.front()).earliest_offset)));
            body.set("nextOffset",
                     Json::integer(static_cast<long long>(next[index])));
            body.set("truncatedFromStart",
                     Json::boolean(plans[index].truncated_from_start));
        }
        if (has_tail) {
            body.set("tailBytes",
                     Json::integer(static_cast<long long>(*tail_bytes)));
        }
        return json_ok(std::move(body));
    }

    Response handle(std::string_view method, std::string_view path,
                    const std::map<std::string, std::string>& query,
                    std::string_view body) {
        if (method == "GET" && path == "/v1/info") {
            return info();
        }
        if (method == "GET" && path == "/v1/skills") {
            return skills_index();
        }
        if (method == "GET" && path.rfind("/v1/skills/", 0) == 0) {
            return skill(path.substr(std::string_view("/v1/skills/").size()));
        }
        if (method == "GET" && path == "/v1/schema") {
            return schema();
        }
        if (method == "POST" && path == "/v1/load") {
            Json request;
            Response error;
            if (!parse_body(std::string(body), request, error)) return error;
            return load(request);
        }
        if (method == "GET" && path == "/v1/io") {
            return io(query);
        }
        if (!loaded) {
            return json_error(409, "not_loaded", "no program is loaded; POST /v1/load first");
        }
        Json request = Json::object();
        if (method == "POST" || method == "DELETE") {
            Response error;
            if (!parse_body(std::string(body), request, error)) return error;
        }
        if (path == "/v1/state" && method == "GET") return state_response();
        if (path == "/v1/step" && method == "POST") return step(request);
        if (path == "/v1/run" && method == "POST") return run(request);
        if (path == "/v1/breakpoints") return breakpoints(method, request, query);
        if (path == "/v1/stack" && method == "GET") return stack(query);
        if (path == "/v1/locals" && method == "GET") return locals_or_globals(query, false);
        if (path == "/v1/globals" && method == "GET") return locals_or_globals(query, true);
        if (path == "/v1/registers" && method == "GET") return registers();
        if (path == "/v1/evaluate" && method == "POST") return evaluate(request);
        if (path == "/v1/disassemble" && method == "GET") return disassemble(query);
        if (path == "/v1/memory/read" && method == "POST") return memory_read(request);
        if (path == "/v1/memory/write" && method == "POST") return memory_write(request);
        if (path == "/v1/restart" && method == "POST") return restart();
        if (path == "/v1/source" && method == "GET") return source(query);
        if (path == "/v1/display" && method == "GET") return display();
        if (path == "/v1/framebuffer" && method == "GET") return framebuffer();
        if (path == "/v1/input" && method == "POST") return input(request);
        if (path == "/v1/input/pointer" && method == "POST") return pointer(request);
        return json_error(404, "not_found", "no such endpoint");
    }
};

Api::Api(DebugSession& session, const ServerConfig& config)
    : impl_(std::make_unique<Impl>(session, config)) {}

Api::~Api() = default;

Response Api::handle(std::string_view method, std::string_view path,
                     const std::map<std::string, std::string>& query,
                     std::string_view body) {
    return impl_->handle(method, path, query, body);
}

}  // namespace krdbg::http::detail
