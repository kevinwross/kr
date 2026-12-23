#include "krdbg/dap.h"

#include "dap_json.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iostream>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "krdbg/session.h"
#include "krdbg/source_text.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace krdbg::dap {
namespace {

// `continue` is one synchronous call into DebugSession::run. The session's own
// guard is ten million instructions; matching it keeps a stalled guest from
// wedging the protocol. A budget stop is reported as a "pause" event and the
// client can send continue again.
constexpr long long kRunBudget = 10'000'000;
constexpr long long kGlobalsVariablesReference = 1;
constexpr long long kMaxMessageBytes = 64 * 1024 * 1024;
// Frame and variable references are only valid while stopped. They are also
// bounded independently of resume so a client polling stackTrace/variables at
// one stop cannot grow the maps for the session lifetime; the least recently
// allocated entries are evicted first and the client can re-request them.
constexpr std::size_t kMaxFrameReferences = 1024;
constexpr std::size_t kMaxVariableGroups = 1024;

std::string trim_copy(std::string text) {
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

std::string normalize_path(std::string text) {
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

std::string file_name_of(const std::string& path) {
    const std::string normalized = normalize_path(path);
    const std::size_t slash = normalized.find_last_of('/');
    return slash == std::string::npos ? normalized : normalized.substr(slash + 1);
}

std::string hex_value(std::uint64_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "0x%llx",
                  static_cast<unsigned long long>(value));
    return buffer;
}

// The code a Halted stop carries ("halted with status 7", "target exited with
// code 7") ends in the guest's exit status. The DAP `exited` event wants it as
// a number; anything without a trailing integer reports zero rather than a made
// up status.
long long trailing_integer(const std::string& text) {
    std::size_t end = text.size();
    while (end > 0 && !std::isdigit(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    if (end == 0) {
        return 0;
    }
    std::size_t begin = end;
    while (begin > 0 && std::isdigit(static_cast<unsigned char>(text[begin - 1]))) {
        --begin;
    }
    const std::string digits = text.substr(begin, end - begin);
    return std::strtoll(digits.c_str(), nullptr, 10);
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
            signed_value = (masked & sign) != 0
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

// `0x10`, `-4`, `0b101`, `42`; a leading/trailing space is trimmed by the
// caller. False when the whole text is not one integer literal.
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

bool parse_address(std::string_view text, std::uint64_t& out) {
    const std::string trimmed = trim_copy(std::string(text));
    if (trimmed.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long value =
        std::strtoull(trimmed.c_str(), &end, 0);
    if (end == nullptr || *end != '\0' || errno != 0) {
        return false;
    }
    out = static_cast<std::uint64_t>(value);
    return true;
}

struct FrameRef {
    std::uint32_t thread = 0;
    int frame = 0;
};

struct VariablesGroup {
    enum class Kind { Locals, Registers, Members };

    Kind kind = Kind::Locals;
    std::uint32_t thread = 0;
    int frame = 0;
    std::vector<MemberView> members;
    struct Register {
        std::string name;
        std::string value;
        std::string type;
    };
    std::vector<Register> registers;
};

} // namespace

struct Server::Impl {
    Impl(DebugSession& debug_session, ServerConfig server_config,
         std::istream& input, std::ostream& output)
        : session(debug_session),
          config(std::move(server_config)),
          in(input),
          out(output),
          launched(config.preloaded) {}

    DebugSession& session;
    ServerConfig config;
    std::istream& in;
    std::ostream& out;

    long long next_seq = 1;
    bool launched = false;
    bool configured = false;
    bool initial_stop_sent = false;
    bool stop_at_entry = false;
    bool terminated = false;
    bool client_exited = false;
    bool protocol_failure = false;

    std::map<long long, FrameRef> frame_refs;
    long long next_frame_id = 1;
    std::map<long long, VariablesGroup> variable_groups;
    long long next_variables_reference = 100;

    // --- framing -----------------------------------------------------------
    bool read_request(Json& request);
    void write_message(const Json& message);
    void write_response(const Json& request, const Json& body);
    void write_error(const Json& request, const std::string& message);
    void write_event(std::string_view event, const Json& body);

    // --- dispatch ----------------------------------------------------------
    int serve();
    void dispatch(const Json& request);
    void handle_initialize(const Json& request);
    void handle_launch(const Json& request, bool attach);
    void handle_configuration_done(const Json& request);
    void handle_set_breakpoints(const Json& request);
    void handle_threads(const Json& request);
    void handle_stack_trace(const Json& request);
    void handle_scopes(const Json& request);
    void handle_variables(const Json& request);
    void handle_source(const Json& request);
    void handle_evaluate(const Json& request);
    void handle_read_memory(const Json& request);
    void handle_continue(const Json& request, bool step, StepMode mode);
    void handle_pause(const Json& request);
    void handle_disconnect(const Json& request);
    void handle_terminate(const Json& request);

    // --- helpers -----------------------------------------------------------
    void maybe_initial_stop();
    void report_stop(const StopResult& result, bool stepped);
    void send_halted_events(const StopResult& result);
    [[nodiscard]] long long thread_id_for(std::uint32_t context) const {
        // DAP thread ids are 1-based indexes over the context list, not the
        // target's own context ids: kr32 numbers its single context 1 while
        // kr232 numbers it 0, and a client should see the same ids either way.
        const std::vector<ContextInfo> contexts = session.contexts();
        for (std::size_t index = 0; index < contexts.size(); ++index) {
            if (contexts[index].id == context) {
                return static_cast<long long>(index) + 1;
            }
        }
        // Invariant: every caller passes either a context returned by
        // contexts() (resolve_thread / handle_threads) or the selected
        // context, which ensure_context keeps in that list. Returning 1 here
        // silently conflated unknown contexts; make the breach loud in every
        // build (assert alone would vanish under NDEBUG).
        std::fprintf(stderr,
                     "krdbg: DAP thread_id_for: unknown context %u\n",
                     static_cast<unsigned>(context));
        std::abort();
    }
    bool resolve_thread(const Json& request, std::uint32_t& context) const;
    bool select_thread(std::uint32_t context);
    [[nodiscard]] long long selected_thread_id() const {
        return thread_id_for(session.selected_context());
    }
    [[nodiscard]] bool same_source(const std::string& left,
                                   const std::string& right) const;
    void add_register_scope(std::uint32_t context, Json& scopes);
    [[nodiscard]] Json variable_entry(const VariableView& variable);
    [[nodiscard]] Json member_entry(const MemberView& member);
    bool evaluate_variable(std::string_view name, std::int64_t frame_id,
                           Json& body);
    bool find_register(std::string_view name, const RegisterDef*& definition,
                       std::string& group, int& index);
    long long store_members(std::vector<MemberView> members);
    long long store_group(VariablesGroup group);
    void clear_references();
    [[nodiscard]] std::optional<std::string> read_source_file(
        const std::string& path) const;
    [[nodiscard]] std::string canonical_source_path(const std::string& path) const;
};

bool Server::Impl::read_request(Json& request) {
    long long length = -1;
    bool saw_header = false;
    std::string line;
    for (;;) {
        if (!std::getline(in, line)) {
            if (saw_header) {
                protocol_failure = true;
                std::fprintf(stderr, "krdbg: dap: truncated message header\n");
            }
            return false;
        }
        saw_header = true;
        while (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            break;
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) {
            protocol_failure = true;
            std::fprintf(stderr, "krdbg: dap: malformed header '%s'\n", line.c_str());
            return false;
        }
        const std::string name = trim_copy(line.substr(0, colon));
        const std::string value = trim_copy(line.substr(colon + 1));
        if (lower_copy(name) == "content-length") {
            char* end = nullptr;
            const long long parsed = std::strtoll(value.c_str(), &end, 10);
            if (end == nullptr || *end != '\0' || parsed < 0) {
                protocol_failure = true;
                std::fprintf(stderr, "krdbg: dap: bad Content-Length '%s'\n",
                             value.c_str());
                return false;
            }
            length = parsed;
        }
    }
    if (length < 0) {
        protocol_failure = true;
        std::fprintf(stderr, "krdbg: dap: message has no Content-Length\n");
        return false;
    }
    if (length > kMaxMessageBytes) {
        protocol_failure = true;
        std::fprintf(stderr, "krdbg: dap: message of %lld bytes is too large\n",
                     length);
        return false;
    }
    std::string body(static_cast<std::size_t>(length), '\0');
    if (length > 0 &&
        !in.read(body.data(), static_cast<std::streamsize>(length))) {
        protocol_failure = true;
        std::fprintf(stderr, "krdbg: dap: truncated message body\n");
        return false;
    }
    std::string error;
    if (!Json::parse(body, request, error)) {
        protocol_failure = true;
        std::fprintf(stderr, "krdbg: dap: invalid JSON: %s\n", error.c_str());
        return false;
    }
    return true;
}

void Server::Impl::write_message(const Json& message) {
    const std::string payload = message.dump();
    out << "Content-Length: " << payload.size() << "\r\n\r\n" << payload;
    out.flush();
}

void Server::Impl::write_response(const Json& request, const Json& body) {
    Json response = Json::object();
    response.set("seq", Json::integer(next_seq++));
    response.set("type", Json::string("response"));
    response.set("request_seq", Json::integer(request.int_field("seq", 0)));
    response.set("success", Json::boolean(true));
    response.set("command", Json::string(request.string_field("command")));
    response.set("body", body);
    write_message(response);
}

void Server::Impl::write_error(const Json& request, const std::string& message) {
    Json error = Json::object();
    error.set("id", Json::integer(1));
    error.set("format", Json::string(message));
    Json body = Json::object();
    body.set("error", std::move(error));
    Json response = Json::object();
    response.set("seq", Json::integer(next_seq++));
    response.set("type", Json::string("response"));
    response.set("request_seq", Json::integer(request.int_field("seq", 0)));
    response.set("success", Json::boolean(false));
    response.set("command", Json::string(request.string_field("command")));
    response.set("message", Json::string(message));
    response.set("body", std::move(body));
    write_message(response);
}

void Server::Impl::write_event(std::string_view event, const Json& body) {
    Json message = Json::object();
    message.set("seq", Json::integer(next_seq++));
    message.set("type", Json::string("event"));
    message.set("event", Json::string(std::string(event)));
    message.set("body", body);
    write_message(message);
}

int Server::Impl::serve() {
    for (;;) {
        Json request;
        if (!read_request(request)) {
            if (protocol_failure) {
                return 2;
            }
            break;
        }
        dispatch(request);
        if (client_exited) {
            break;
        }
    }
    out.flush();
    return protocol_failure ? 2 : 0;
}

void Server::Impl::dispatch(const Json& request) {
    const std::string command = request.string_field("command");
    if (command == "initialize") {
        handle_initialize(request);
    } else if (command == "launch") {
        handle_launch(request, false);
    } else if (command == "attach") {
        handle_launch(request, true);
    } else if (command == "configurationDone") {
        handle_configuration_done(request);
    } else if (command == "setBreakpoints") {
        handle_set_breakpoints(request);
    } else if (command == "setExceptionBreakpoints" ||
               command == "setFunctionBreakpoints") {
        // The capability says neither is supported, but a client may still send
        // the request. An empty, successful list is the truthful answer: no
        // breakpoints were installed.
        Json body = Json::object();
        body.set("breakpoints", Json::array());
        write_response(request, body);
    } else if (command == "threads") {
        handle_threads(request);
    } else if (command == "stackTrace") {
        handle_stack_trace(request);
    } else if (command == "scopes") {
        handle_scopes(request);
    } else if (command == "variables") {
        handle_variables(request);
    } else if (command == "source") {
        handle_source(request);
    } else if (command == "evaluate") {
        handle_evaluate(request);
    } else if (command == "readMemory") {
        handle_read_memory(request);
    } else if (command == "continue") {
        handle_continue(request, false, StepMode::Instruction);
    } else if (command == "next") {
        handle_continue(request, true, StepMode::LineOver);
    } else if (command == "stepIn") {
        handle_continue(request, true, StepMode::LineIn);
    } else if (command == "stepOut") {
        handle_continue(request, true, StepMode::LineOut);
    } else if (command == "pause") {
        handle_pause(request);
    } else if (command == "disconnect") {
        handle_disconnect(request);
    } else if (command == "terminate") {
        handle_terminate(request);
    } else {
        write_error(request,
                    "unsupported request '" + command + "' (krdbg DAP)");
    }
}

void Server::Impl::handle_initialize(const Json& request) {
    Json body = Json::object();
    body.set("supportsConfigurationDoneRequest", Json::boolean(true));
    body.set("supportsFunctionBreakpoints", Json::boolean(false));
    body.set("supportsConditionalBreakpoints", Json::boolean(false));
    body.set("supportsHitConditionalBreakpoints", Json::boolean(false));
    body.set("supportsEvaluateForHovers", Json::boolean(true));
    body.set("supportsStepBack", Json::boolean(false));
    body.set("supportsSetVariable", Json::boolean(false));
    body.set("supportsSetExpression", Json::boolean(false));
    body.set("supportsRestartRequest", Json::boolean(false));
    body.set("supportsExceptionOptions", Json::boolean(false));
    body.set("supportsExceptionInfoRequest", Json::boolean(false));
    body.set("supportsTerminateRequest", Json::boolean(true));
    body.set("supportsDisassembleRequest", Json::boolean(false));
    body.set("supportsReadMemoryRequest", Json::boolean(true));
    body.set("supportsWriteMemoryRequest", Json::boolean(false));
    body.set("supportsLoadedSourcesRequest", Json::boolean(false));
    body.set("supportsDelayedStackTraceLoading", Json::boolean(false));
    body.set("supportsSteppingGranularity", Json::boolean(true));
    body.set("supportsTerminateThreadsRequest", Json::boolean(false));
    body.set("supportsCancelRequest", Json::boolean(false));
    body.set("supportTerminateDebuggee", Json::boolean(true));
    body.set("exceptionBreakpointFilters", Json::array());
    write_response(request, body);
    // The DAP order is initialize response, then the initialized event, then the
    // launch/attach and configuration requests.
    write_event("initialized", Json::object());
}

void Server::Impl::handle_launch(const Json& request, bool attach) {
    const Json* arguments = request.find("arguments");
    LaunchRequest launch_request;
    if (arguments != nullptr) {
        launch_request.program = arguments->string_field("program");
        launch_request.source = arguments->string_field("source");
        launch_request.project = arguments->string_field("project");
        launch_request.target = arguments->string_field("target");
        launch_request.source_root = arguments->string_field("sourceRoot");
        launch_request.cwd = arguments->string_field("cwd");
        launch_request.stop_at_entry =
            arguments->bool_field("stopAtEntry", false) ||
            arguments->bool_field("stopOnEntry", false);
        if (const Json* args = arguments->find("args");
            args != nullptr && args->is_array()) {
            for (const Json& item : args->elements()) {
                launch_request.args.push_back(item.as_string());
            }
        }
    }
    int named = 0;
    named += launch_request.program.empty() ? 0 : 1;
    named += launch_request.source.empty() ? 0 : 1;
    named += launch_request.project.empty() ? 0 : 1;
    if (named > 1) {
        write_error(request,
                    "launch names more than one of program, source and project");
        return;
    }
    if (!config.launch && !launched && named == 0) {
        write_error(request,
                    "launch names no program and the command line loaded none");
        return;
    }
    LaunchResult result;
    if (config.launch) {
        std::string error;
        if (!config.launch(launch_request, result, error)) {
            write_error(request,
                        error.empty() ? "cannot start the debuggee" : error);
            return;
        }
    } else if (!launched && named == 0) {
        write_error(request, "no program to debug");
        return;
    }
    (void)attach;
    launched = true;
    stop_at_entry = launch_request.stop_at_entry;
    Json body = Json::object();
    if (!result.program_path.empty()) {
        body.set("program", Json::string(result.program_path));
    }
    write_response(request, body);
    maybe_initial_stop();
}

void Server::Impl::handle_configuration_done(const Json& request) {
    configured = true;
    write_response(request, Json::object());
    maybe_initial_stop();
}

void Server::Impl::maybe_initial_stop() {
    if (!launched || !configured || initial_stop_sent || terminated) {
        return;
    }
    initial_stop_sent = true;
    if (!stop_at_entry && config.initial_stop) {
        config.initial_stop();
    }
    Json body = Json::object();
    body.set("reason", Json::string("entry"));
    body.set("threadId", Json::integer(selected_thread_id()));
    body.set("allThreadsStopped", Json::boolean(true));
    body.set("description",
             Json::string(stop_at_entry ? "stopped at the program entry"
                                        : "stopped in the program"));
    write_event("stopped", body);
}

bool Server::Impl::same_source(const std::string& left,
                               const std::string& right) const {
    if (normalize_path(left) == normalize_path(right)) {
        return true;
    }
    const SourceFile* left_source = session.source_for(left);
    const SourceFile* right_source = session.source_for(right);
    return left_source != nullptr && right_source != nullptr &&
           left_source->id == right_source->id;
}

std::string Server::Impl::canonical_source_path(const std::string& path) const {
    const SourceFile* source = session.source_for(path);
    return source != nullptr ? source->path : path;
}

void Server::Impl::handle_set_breakpoints(const Json& request) {
    const Json* arguments = request.find("arguments");
    const Json* source_json = arguments != nullptr ? arguments->find("source")
                                                   : nullptr;
    const std::string path =
        source_json != nullptr ? source_json->string_field("path") : std::string{};
    if (path.empty()) {
        write_error(request, "setBreakpoints needs a source path");
        return;
    }
    const std::string file = canonical_source_path(path);
    const SourceFile* source = session.source_for(file);
    // Replacing one source's breakpoints: remove every existing line breakpoint
    // that resolves to the same source, so the client's list is authoritative.
    const std::vector<BreakpointView> existing = session.breakpoints();
    for (const BreakpointView& breakpoint : existing) {
        if (breakpoint.has_line && same_source(breakpoint.file, file)) {
            session.remove_breakpoint(breakpoint.id);
        }
    }
    Json results = Json::array();
    const Json* requested = arguments != nullptr ? arguments->find("breakpoints")
                                                 : nullptr;
    if (requested != nullptr && requested->is_array()) {
        for (const Json& wanted : requested->elements()) {
            const long long line = wanted.int_field("line", 0);
            const std::string condition = wanted.string_field("condition");
            const std::string hit_condition = wanted.string_field("hitCondition");
            const std::string log_message = wanted.string_field("logMessage");
            Json entry = Json::object();
            entry.set("line", Json::integer(line));
            Json source_object = Json::object();
            source_object.set("name", Json::string(source != nullptr
                                                       ? source->name
                                                       : file_name_of(path)));
            // Echo the path the client sent: it is what the client resolves and
            // sends back for a `source` request. The canonical recorded path
            // stays internal (it matched the debug info).
            source_object.set("path", Json::string(path));
            entry.set("source", source_object);
            if (line <= 0 || !condition.empty() || !hit_condition.empty() ||
                !log_message.empty()) {
                entry.set("verified", Json::boolean(false));
                entry.set("message", Json::string(
                                         "krdbg supports line breakpoints only "
                                         "(no conditions, hit counts or log "
                                         "messages)"));
                results.push(std::move(entry));
                continue;
            }
            const BreakpointId id = session.add_line_breakpoint(
                file, static_cast<int>(line));
            bool verified = false;
            std::uint64_t address = 0;
            for (const BreakpointView& view : session.breakpoints()) {
                if (view.id == id) {
                    address = view.address;
                    verified = view.has_line && view.address != 0;
                    break;
                }
            }
            entry.set("id", Json::integer(id));
            entry.set("verified", Json::boolean(verified));
            if (verified) {
                entry.set("instructionReference", Json::string(hex_value(address)));
            } else {
                entry.set("message", Json::string(
                                         "no executable code for this line in "
                                         "the loaded image"));
            }
            results.push(std::move(entry));
        }
    }
    Json body = Json::object();
    body.set("breakpoints", std::move(results));
    write_response(request, body);
}

void Server::Impl::handle_threads(const Json& request) {
    Json threads = Json::array();
    const std::vector<ContextInfo> contexts = session.contexts();
    for (std::size_t index = 0; index < contexts.size(); ++index) {
        const ContextInfo& context = contexts[index];
        Json entry = Json::object();
        entry.set("id", Json::integer(static_cast<long long>(index) + 1));
        entry.set("name",
                  Json::string(context.name.empty()
                                   ? "Context " + std::to_string(context.id)
                                   : context.name));
        threads.push(std::move(entry));
    }
    Json body = Json::object();
    body.set("threads", std::move(threads));
    write_response(request, body);
}

bool Server::Impl::resolve_thread(const Json& request,
                                  std::uint32_t& context) const {
    const Json* arguments = request.find("arguments");
    const long long thread_id =
        arguments != nullptr ? arguments->int_field("threadId", 0) : 0;
    const std::vector<ContextInfo> contexts = session.contexts();
    if (contexts.empty()) {
        return false;
    }
    if (thread_id <= 0) {
        context = session.selected_context();
        return true;
    }
    for (const ContextInfo& candidate : contexts) {
        if (thread_id_for(candidate.id) == thread_id) {
            context = candidate.id;
            return true;
        }
    }
    return false;
}

bool Server::Impl::select_thread(std::uint32_t context) {
    return session.select_context(context);
}

void Server::Impl::handle_stack_trace(const Json& request) {
    const Json* arguments = request.find("arguments");
    std::uint32_t context = 0;
    if (!resolve_thread(request, context)) {
        write_error(request, "stackTrace needs a known threadId");
        return;
    }
    if (!select_thread(context)) {
        write_error(request, "cannot select thread " +
                                 std::to_string(thread_id_for(context)));
        return;
    }
    const std::vector<FrameView> stack = session.call_stack();
    long long start = arguments != nullptr ? arguments->int_field("startFrame", 0) : 0;
    const long long levels =
        arguments != nullptr ? arguments->int_field("levels", 0) : 0;
    if (start < 0) {
        start = 0;
    }
    Json frames = Json::array();
    long long count = 0;
    for (std::size_t index = static_cast<std::size_t>(start);
         index < stack.size(); ++index) {
        if (levels > 0 && count >= levels) {
            break;
        }
        const FrameView& frame = stack[index];
        const long long frame_id = next_frame_id++;
        if (frame_refs.size() >= kMaxFrameReferences) {
            frame_refs.erase(frame_refs.begin());
        }
        frame_refs[frame_id] = FrameRef{context, static_cast<int>(index)};
        Json entry = Json::object();
        entry.set("id", Json::integer(frame_id));
        entry.set("name", Json::string(frame.function.empty()
                                           ? hex_value(frame.pc)
                                           : frame.function));
        const LineInfo* line = session.line_at(frame.pc);
        if (line != nullptr && line->source < session.info().sources.size()) {
            const SourceFile& source = session.info().sources[line->source];
            Json source_object = Json::object();
            source_object.set("name", Json::string(source.name));
            source_object.set("path", Json::string(source.path));
            entry.set("source", std::move(source_object));
            entry.set("line", Json::integer(line->line));
            entry.set("column", Json::integer(1));
        }
        entry.set("instructionPointerReference",
                  Json::string(hex_value(frame.pc)));
        frames.push(std::move(entry));
        ++count;
    }
    Json body = Json::object();
    body.set("stackFrames", std::move(frames));
    body.set("totalFrames", Json::integer(static_cast<long long>(stack.size())));
    write_response(request, body);
}

void Server::Impl::add_register_scope(std::uint32_t context, Json& scopes) {
    const TargetLayout& layout = session.layout(context);
    VariablesGroup group;
    group.kind = VariablesGroup::Kind::Registers;
    for (const RegisterGroup& register_group : layout.groups) {
        if (register_group.registers.empty() ||
            register_group.kind == GroupKind::Matrix) {
            continue;
        }
        for (std::size_t index = 0; index < register_group.registers.size();
             ++index) {
            const RegisterDef& definition = register_group.registers[index];
            ScalarValue value;
            VariablesGroup::Register entry;
            entry.name = definition.label.empty() ? definition.id : definition.label;
            entry.type = register_type_name(definition);
            if (session.read_value(register_group.id,
                                   static_cast<int>(index), value)) {
                entry.value = format_register_value(definition, value);
            } else {
                entry.value.assign(1, '?');
            }
            group.registers.push_back(std::move(entry));
        }
    }
    if (group.registers.empty()) {
        return;
    }
    const long long reference = store_group(std::move(group));
    Json scope = Json::object();
    scope.set("name", Json::string("Registers"));
    scope.set("variablesReference", Json::integer(reference));
    scope.set("expensive", Json::boolean(false));
    scopes.push(std::move(scope));
}

void Server::Impl::handle_scopes(const Json& request) {
    const Json* arguments = request.find("arguments");
    const long long frame_id =
        arguments != nullptr ? arguments->int_field("frameId", 0) : 0;
    const auto found = frame_refs.find(frame_id);
    if (found == frame_refs.end()) {
        write_error(request, "scopes needs a frameId from stackTrace");
        return;
    }
    const FrameRef frame = found->second;
    if (!select_thread(frame.thread)) {
        write_error(request, "cannot select the frame's thread");
        return;
    }
    Json scopes = Json::array();
    {
        VariablesGroup group;
        group.kind = VariablesGroup::Kind::Locals;
        group.thread = frame.thread;
        group.frame = frame.frame;
        const long long reference = store_group(std::move(group));
        Json scope = Json::object();
        scope.set("name", Json::string("Locals"));
        scope.set("variablesReference", Json::integer(reference));
        scope.set("expensive", Json::boolean(false));
        scope.set("presentationHint", Json::string("locals"));
        scopes.push(std::move(scope));
    }
    add_register_scope(frame.thread, scopes);
    {
        Json scope = Json::object();
        scope.set("name", Json::string("Globals"));
        scope.set("variablesReference",
                  Json::integer(kGlobalsVariablesReference));
        scope.set("expensive", Json::boolean(false));
        scope.set("presentationHint", Json::string("globals"));
        scopes.push(std::move(scope));
    }
    Json body = Json::object();
    body.set("scopes", std::move(scopes));
    write_response(request, body);
}

long long Server::Impl::store_members(std::vector<MemberView> members) {
    VariablesGroup group;
    group.kind = VariablesGroup::Kind::Members;
    group.members = std::move(members);
    return store_group(std::move(group));
}

long long Server::Impl::store_group(VariablesGroup group) {
    const long long reference = next_variables_reference++;
    variable_groups[reference] = std::move(group);
    while (variable_groups.size() > kMaxVariableGroups) {
        variable_groups.erase(variable_groups.begin());
    }
    return reference;
}

void Server::Impl::clear_references() {
    frame_refs.clear();
    variable_groups.clear();
}

Json Server::Impl::variable_entry(const VariableView& variable) {
    Json entry = Json::object();
    entry.set("name", Json::string(variable.name));
    entry.set("value", Json::string(variable.value.empty() ? "?" : variable.value));
    if (!variable.type_name.empty()) {
        entry.set("type", Json::string(variable.type_name));
    }
    long long reference = 0;
    if (variable.has_children) {
        std::vector<MemberView> members = session.members(variable);
        if (!members.empty()) {
            reference = store_members(std::move(members));
        }
    }
    entry.set("variablesReference", Json::integer(reference));
    if (variable.has_storage_address) {
        entry.set("memoryReference",
                  Json::string(hex_value(variable.storage_address)));
    }
    return entry;
}

Json Server::Impl::member_entry(const MemberView& member) {
    Json entry = Json::object();
    entry.set("name", Json::string(member.name));
    entry.set("value", Json::string(member.value.empty() ? "?" : member.value));
    if (!member.type_name.empty()) {
        entry.set("type", Json::string(member.type_name));
    }
    long long reference = 0;
    if (member.has_children && !member.storage.empty()) {
        std::vector<MemberView> members = session.members(member);
        if (!members.empty()) {
            reference = store_members(std::move(members));
        }
    }
    entry.set("variablesReference", Json::integer(reference));
    return entry;
}

void Server::Impl::handle_variables(const Json& request) {
    const Json* arguments = request.find("arguments");
    const long long reference =
        arguments != nullptr ? arguments->int_field("variablesReference", 0) : 0;
    Json variables = Json::array();
    if (reference == kGlobalsVariablesReference) {
        for (const VariableView& variable : session.globals()) {
            variables.push(variable_entry(variable));
        }
    } else {
        const auto found = variable_groups.find(reference);
        if (found == variable_groups.end()) {
            write_error(request, "unknown variablesReference " +
                                     std::to_string(reference));
            return;
        }
        VariablesGroup& group = found->second;
        switch (group.kind) {
        case VariablesGroup::Kind::Locals:
            if (!select_thread(group.thread)) {
                write_error(request, "cannot select the variables' thread");
                return;
            }
            for (const VariableView& variable : session.locals(group.frame)) {
                variables.push(variable_entry(variable));
            }
            break;
        case VariablesGroup::Kind::Registers:
            for (const VariablesGroup::Register& entry : group.registers) {
                Json variable = Json::object();
                variable.set("name", Json::string(entry.name));
                variable.set("value", Json::string(entry.value));
                variable.set("type", Json::string(entry.type));
                variable.set("variablesReference", Json::integer(0));
                variables.push(std::move(variable));
            }
            break;
        case VariablesGroup::Kind::Members:
            for (const MemberView& member : group.members) {
                variables.push(member_entry(member));
            }
            break;
        }
    }
    Json body = Json::object();
    body.set("variables", std::move(variables));
    write_response(request, body);
}

std::optional<std::string> Server::Impl::read_source_file(
    const std::string& path) const {
    if (path.empty()) {
        return std::nullopt;
    }
    std::vector<std::filesystem::path> candidates;
    candidates.emplace_back(path);
    for (const std::string& root : config.source_roots) {
        if (!root.empty()) {
            candidates.emplace_back(
                std::filesystem::path(root) / std::filesystem::path(path));
        }
    }
    for (const std::filesystem::path& candidate : candidates) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(candidate, error) || error) {
            continue;
        }
        std::ifstream input(candidate, std::ios::binary);
        if (!input) {
            continue;
        }
        std::ostringstream content;
        content << input.rdbuf();
        return content.str();
    }
    return std::nullopt;
}

void Server::Impl::handle_source(const Json& request) {
    const Json* arguments = request.find("arguments");
    const Json* source_json = arguments != nullptr ? arguments->find("source")
                                                   : nullptr;
    const long long source_reference =
        arguments != nullptr ? arguments->int_field("sourceReference", 0) : 0;
    const std::string path =
        source_json != nullptr ? source_json->string_field("path") : std::string{};
    if (source_reference > 0) {
        write_error(request,
                    "sourceReference content is not served: krdbg reports "
                    "source paths, not embedded text");
        return;
    }
    if (path.empty()) {
        write_error(request, "source needs a path");
        return;
    }
    const std::optional<std::string> content = read_source_file(path);
    if (!content.has_value()) {
        write_error(request, "cannot read source file '" + path + "'");
        return;
    }
    Json body = Json::object();
    // The served text is LF on every host and checkout: the client never sees
    // the working tree's line endings (source_text.h).
    body.set("content", Json::string(normalized_source_text(*content)));
    body.set("mimeType", Json::string("text/x-c"));
    write_response(request, body);
}

bool Server::Impl::find_register(std::string_view name,
                                 const RegisterDef*& definition,
                                 std::string& group, int& index) {
    std::string wanted(name);
    if (!wanted.empty() && wanted.front() == '$') {
        wanted.erase(wanted.begin());
    }
    const std::string lower = lower_copy(wanted);
    const TargetLayout& layout = session.layout();
    for (const RegisterGroup& register_group : layout.groups) {
        // `Registers` and `Values` groups both hold named registers the machine
        // can read (the fake target keeps PC in a Values group); matrix and
        // flag groups are expanded through variables and read_flags instead.
        if (register_group.registers.empty()) {
            continue;
        }
        for (std::size_t position = 0; position < register_group.registers.size();
             ++position) {
            const RegisterDef& candidate = register_group.registers[position];
            if (lower_copy(candidate.id) == lower ||
                lower_copy(candidate.label) == lower) {
                definition = &candidate;
                group = register_group.id;
                index = static_cast<int>(position);
                return true;
            }
        }
    }
    return false;
}

bool Server::Impl::evaluate_variable(std::string_view expression,
                                     std::int64_t frame_id, Json& body) {
    std::vector<std::string> parts;
    {
        std::string current;
        for (const char ch : std::string(expression)) {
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
            return false;
        }
    }
    // Resolve in the requested frame's locals, then in the globals.
    std::vector<VariableView> variables;
    std::uint32_t context = session.selected_context();
    int frame_index = 0;
    if (frame_id > 0) {
        const auto found = frame_refs.find(frame_id);
        if (found == frame_refs.end()) {
            return false;
        }
        context = found->second.thread;
        frame_index = found->second.frame;
    }
    if (!select_thread(context)) {
        return false;
    }
    variables = session.locals(frame_index);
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
        return false;
    }
    if (parts.size() == 1) {
        body.set("result", Json::string(variable->value.empty() ? "?"
                                                               : variable->value));
        if (!variable->type_name.empty()) {
            body.set("type", Json::string(variable->type_name));
        }
        long long reference = 0;
        if (variable->has_children) {
            std::vector<MemberView> members = session.members(*variable);
            if (!members.empty()) {
                reference = store_members(std::move(members));
            }
        }
        body.set("variablesReference", Json::integer(reference));
        return true;
    }
    std::optional<MemberView> member;
    std::vector<MemberView> members = session.members(*variable);
    for (std::size_t index = 1; index < parts.size(); ++index) {
        std::optional<MemberView> next;
        for (const MemberView& candidate : members) {
            if (candidate.name == parts[index]) {
                next = candidate;
                break;
            }
        }
        if (!next.has_value()) {
            return false;
        }
        member = next;
        if (index + 1 < parts.size()) {
            if (!member->has_children || member->storage.empty()) {
                return false;
            }
            members = session.members(*member);
        }
    }
    if (!member.has_value()) {
        return false;
    }
    body.set("result", Json::string(member->value.empty() ? "?" : member->value));
    if (!member->type_name.empty()) {
        body.set("type", Json::string(member->type_name));
    }
    long long reference = 0;
    if (member->has_children && !member->storage.empty()) {
        std::vector<MemberView> children = session.members(*member);
        if (!children.empty()) {
            reference = store_members(std::move(children));
        }
    }
    body.set("variablesReference", Json::integer(reference));
    return true;
}

void Server::Impl::handle_evaluate(const Json& request) {
    const Json* arguments = request.find("arguments");
    const std::string expression =
        arguments != nullptr
            ? trim_copy(arguments->string_field("expression"))
            : std::string{};
    const std::int64_t frame_id =
        arguments != nullptr ? arguments->int_field("frameId", 0) : 0;
    if (expression.empty()) {
        write_error(request, "evaluate needs an expression");
        return;
    }
    Json body = Json::object();
    long long literal = 0;
    if (parse_integer_literal(expression, literal)) {
        body.set("result", Json::string(std::to_string(literal)));
        body.set("type", Json::string("int"));
        body.set("variablesReference", Json::integer(0));
        write_response(request, body);
        return;
    }
    const RegisterDef* definition = nullptr;
    std::string group;
    int index = 0;
    if (find_register(expression, definition, group, index)) {
        ScalarValue value;
        if (!session.read_value(group, index, value)) {
            write_error(request, "cannot read register '" + expression + "'");
            return;
        }
        body.set("result", Json::string(format_register_value(*definition, value)));
        body.set("type", Json::string(register_type_name(*definition)));
        body.set("variablesReference", Json::integer(0));
        write_response(request, body);
        return;
    }
    if (frame_id > 0) {
        const auto found = frame_refs.find(frame_id);
        if (found != frame_refs.end()) {
            (void)select_thread(found->second.thread);
        }
    }
    if (evaluate_variable(expression, frame_id, body)) {
        write_response(request, body);
        return;
    }
    write_error(request, "cannot evaluate '" + expression +
                             "' (krdbg evaluates integer literals, register "
                             "names and variable/member names)");
}

void Server::Impl::handle_read_memory(const Json& request) {
    const Json* arguments = request.find("arguments");
    const std::string memory_reference =
        arguments != nullptr ? arguments->string_field("memoryReference")
                             : std::string{};
    std::uint64_t address = 0;
    if (!parse_address(memory_reference, address)) {
        write_error(request, "readMemory needs a numeric memoryReference");
        return;
    }
    const long long offset =
        arguments != nullptr ? arguments->int_field("offset", 0) : 0;
    const long long count =
        arguments != nullptr ? arguments->int_field("count", 0) : 0;
    if (count < 0 || count > 1LL * 1024 * 1024) {
        write_error(request, "readMemory count is out of range");
        return;
    }
    address = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(address) + offset);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));
    const bool readable =
        session.read_memory(address, std::span<std::uint8_t>(bytes));
    Json body = Json::object();
    body.set("address", Json::integer(static_cast<long long>(address)));
    body.set("data", Json::string(readable ? base64_encode(bytes) : std::string{}));
    if (!readable) {
        body.set("unreadableBytes", Json::integer(count));
    }
    write_response(request, body);
}

void Server::Impl::send_halted_events(const StopResult& result) {
    Json exited = Json::object();
    exited.set("exitCode", Json::integer(trailing_integer(result.message)));
    write_event("exited", exited);
    write_event("terminated", Json::object());
    terminated = true;
}

void Server::Impl::report_stop(const StopResult& result, bool stepped) {
    if (result.kind == StopKind::Halted) {
        send_halted_events(result);
        return;
    }
    std::string reason = "step";
    switch (result.kind) {
    case StopKind::Retired:
        reason = (stepped && result.message != "breakpoint") ? "step"
                                                             : "breakpoint";
        break;
    case StopKind::Interrupted:
        reason = "pause";
        break;
    case StopKind::Unresolved:
        // Not produced by the DAP request set (which has no run-to-line); keep
        // the mapping exhaustive without inventing a guest exception.
        reason = "pause";
        break;
    case StopKind::Fault:
        reason = "exception";
        break;
    case StopKind::Budget:
        reason = "pause";
        break;
    case StopKind::Halted:
        break;
    }
    Json body = Json::object();
    body.set("reason", Json::string(reason));
    body.set("threadId", Json::integer(selected_thread_id()));
    body.set("allThreadsStopped", Json::boolean(true));
    if (reason == "breakpoint") {
        Json ids = Json::array();
        const std::uint64_t pc = session.pc();
        for (const BreakpointView& breakpoint : session.breakpoints()) {
            if (!breakpoint.enabled) {
                continue;
            }
            const bool hit =
                breakpoint.has_line
                    ? std::find(breakpoint.addresses.begin(),
                                breakpoint.addresses.end(),
                                pc) != breakpoint.addresses.end()
                    : breakpoint.address == pc;
            if (!hit) {
                continue;
            }
            // An unresolved line breakpoint keeps address 0; a real hit at
            // address 0 is not a thing on these machines, but check anyway.
            if (breakpoint.has_line && breakpoint.addresses.empty()) {
                continue;
            }
            ids.push(Json::integer(breakpoint.id));
        }
        body.set("hitBreakpointIds", std::move(ids));
    }
    if (result.kind == StopKind::Budget) {
        body.set("description",
                 Json::string("instruction budget exhausted; send continue to "
                              "resume"));
    } else if (!result.message.empty()) {
        body.set("description", Json::string(result.message));
    }
    write_event("stopped", body);
}

void Server::Impl::handle_continue(const Json& request, bool step,
                                   StepMode mode) {
    const Json* arguments = request.find("arguments");
    const std::string granularity =
        arguments != nullptr ? arguments->string_field("granularity") : std::string{};
    if (terminated) {
        write_error(request, "the debuggee has terminated");
        return;
    }
    if (!launched) {
        write_error(request, "no debuggee: send launch or attach first");
        return;
    }
    if (step) {
        const bool instruction = granularity == "instruction";
        const bool has_line = session.line_at(session.pc()) != nullptr;
        if (instruction || !has_line) {
            // No line record at the PC (or the client asked for instruction
            // granularity): the line stepper would have no line to leave, so
            // step by instruction instead.
            switch (mode) {
            case StepMode::LineOver: mode = StepMode::InstructionOver; break;
            case StepMode::LineIn: mode = StepMode::Instruction; break;
            case StepMode::LineOut: mode = StepMode::InstructionOut; break;
            default: break;
            }
        }
    }
    write_response(request, Json::object());
    // References name frames and variables of the stop being left; the guest
    // is about to run, so they cannot remain valid.
    clear_references();
    // Continue/step from a breakpoint stop executes the breakpoint instruction
    // once; otherwise the synchronous continue would stop at the same PC.
    session.resume_over_current_breakpoint();
    StopResult result = step ? session.step(mode) : session.run(kRunBudget);
    // A guest sleep is reported as a short "sleep" budget frame so the current
    // PC stays truthful; a synchronous continue keeps going through those
    // frames until a real stop, just as the UI's run loop does.
    while (!step && result.kind == StopKind::Budget && result.message == "sleep") {
        result = session.run(kRunBudget);
    }
    report_stop(result, step);
}

void Server::Impl::handle_pause(const Json& request) {
    // The server is synchronous: continue runs to completion inside the request
    // handler, so a pause request cannot arrive while the machine is running.
    // Reporting failure is truthful; silently succeeding would claim an ability
    // the transport cannot provide (docs/dap.md).
    write_error(request,
                "pause is not available: the krdbg DAP server is synchronous and "
                "continue runs to a breakpoint, a halt or the run budget");
}

void Server::Impl::handle_disconnect(const Json& request) {
    write_response(request, Json::object());
    client_exited = true;
}

void Server::Impl::handle_terminate(const Json& request) {
    write_response(request, Json::object());
    if (!terminated) {
        write_event("terminated", Json::object());
        terminated = true;
    }
    client_exited = true;
}

Server::Server(DebugSession& session, ServerConfig config, std::istream& in,
               std::ostream& out)
    : impl_(std::make_unique<Impl>(session, std::move(config), in, out)) {}

Server::~Server() = default;

int Server::serve() { return impl_->serve(); }

int serve_stdio(DebugSession& session, ServerConfig config) {
#if defined(_WIN32)
    // DAP counts bytes. Windows' default text mode would rewrite every '\n' the
    // JSON payload contains as "\r\n" and make the Content-Length wrong.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Server server(session, std::move(config), std::cin, std::cout);
    return server.serve();
}

} // namespace krdbg::dap
