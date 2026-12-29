#include "krdbg/http.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "http_api.h"

namespace krdbg::http {
namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
void close_socket(Socket socket) { ::closesocket(socket); }
int send_bytes(Socket socket, const char* data, int length) {
    return ::send(socket, data, length, 0);
}
int receive_bytes(Socket socket, char* data, int length) {
    return ::recv(socket, data, length, 0);
}
#else
using Socket = int;
constexpr Socket kInvalidSocket = -1;
void close_socket(Socket socket) { ::close(socket); }
int send_bytes(Socket socket, const char* data, int length) {
#if defined(MSG_NOSIGNAL)
    return static_cast<int>(::send(socket, data, static_cast<std::size_t>(length),
                                   MSG_NOSIGNAL));
#else
    return static_cast<int>(::send(socket, data, static_cast<std::size_t>(length), 0));
#endif
}
int receive_bytes(Socket socket, char* data, int length) {
    return static_cast<int>(::recv(socket, data, static_cast<std::size_t>(length), 0));
}
#endif

constexpr std::size_t kMaxHeaderBytes = 32 * 1024;
constexpr std::size_t kMaxBodyBytes = 1024 * 1024;

std::string lower(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return result;
}

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char ch : text) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                              static_cast<unsigned char>(ch));
                out += buffer;
            } else {
                out.push_back(ch);
            }
        }
    }
    return out;
}

struct Request {
    std::string method;
    std::string target;
    std::string body;
    std::map<std::string, std::string> headers;
};

struct ParseFailure {
    int status = 400;
    std::string code;
    std::string message;
};

bool send_all(Socket socket, std::string_view bytes) {
    while (!bytes.empty()) {
        const int chunk = static_cast<int>(
            std::min<std::size_t>(bytes.size(), static_cast<std::size_t>(1 << 20)));
        const int sent = send_bytes(socket, bytes.data(), chunk);
        if (sent <= 0) {
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(sent));
    }
    return true;
}

void send_response(Socket socket, const detail::Response& response) {
    const char* reason = "OK";
    switch (response.status) {
    case 200: reason = "OK"; break;
    case 201: reason = "Created"; break;
    case 202: reason = "Accepted"; break;
    case 204: reason = "No Content"; break;
    case 400: reason = "Bad Request"; break;
    case 401: reason = "Unauthorized"; break;
    case 403: reason = "Forbidden"; break;
    case 404: reason = "Not Found"; break;
    case 405: reason = "Method Not Allowed"; break;
    case 409: reason = "Conflict"; break;
    case 413: reason = "Payload Too Large"; break;
    case 415: reason = "Unsupported Media Type"; break;
    case 417: reason = "Expectation Failed"; break;
    case 422: reason = "Unprocessable Content"; break;
    case 429: reason = "Too Many Requests"; break;
    case 500: reason = "Internal Server Error"; break;
    case 501: reason = "Not Implemented"; break;
    default: reason = "Error"; break;
    }
    std::string wire;
    wire.reserve(response.body.size() + 256);
    wire += "HTTP/1.1 ";
    wire += std::to_string(response.status);
    wire += " ";
    wire += reason;
    wire += "\r\nContent-Type: ";
    wire += response.content_type;
    wire += "\r\nContent-Length: ";
    wire += std::to_string(response.body.size());
    wire += "\r\nConnection: close\r\nCache-Control: no-store\r\n";
    wire += "\r\n";
    wire += response.body;
    (void)send_all(socket, wire);
}

detail::Response error_response(int status, std::string_view code,
                                std::string_view message) {
    detail::Response response;
    response.status = status;
    response.body = "{\"error\":{\"code\":\"" + json_escape(code) +
                    "\",\"message\":\"" + json_escape(message) + "\"}}";
    return response;
}

bool parse_content_length(const std::string& text, std::size_t& out) {
    if (text.empty()) {
        return false;
    }
    std::size_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        value = value * 10 + static_cast<std::size_t>(ch - '0');
        if (value > kMaxBodyBytes) {
            return false;
        }
    }
    out = value;
    return true;
}

bool decode_url_component(std::string_view text, std::string& out) {
    out.clear();
    auto hex = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char ch = text[index];
        if (ch == '+') {
            out.push_back(' ');
        } else if (ch == '%') {
            if (index + 2 >= text.size()) {
                return false;
            }
            const int high = hex(text[index + 1]);
            const int low = hex(text[index + 2]);
            if (high < 0 || low < 0) {
                return false;
            }
            out.push_back(static_cast<char>((high << 4) | low));
            index += 2;
        } else {
            out.push_back(ch);
        }
    }
    return true;
}

bool parse_target(std::string_view target, std::string& path,
                  std::map<std::string, std::string>& query) {
    path.clear();
    query.clear();
    if (target.empty() || target.front() != '/') {
        return false;
    }
    const std::size_t question = target.find('?');
    const std::string_view raw_path = target.substr(0, question);
    if (!decode_url_component(raw_path, path)) {
        return false;
    }
    if (question == std::string_view::npos) {
        return true;
    }
    std::string_view rest = target.substr(question + 1);
    while (!rest.empty()) {
        const std::size_t ampersand = rest.find('&');
        const std::string_view pair = rest.substr(0, ampersand);
        rest = ampersand == std::string_view::npos ? std::string_view{}
                                                    : rest.substr(ampersand + 1);
        if (pair.empty()) {
            continue;
        }
        const std::size_t equals = pair.find('=');
        std::string key;
        std::string value;
        if (!decode_url_component(pair.substr(0, equals), key) ||
            (equals != std::string_view::npos &&
             !decode_url_component(pair.substr(equals + 1), value))) {
            return false;
        }
        query[std::move(key)] = std::move(value);
    }
    return true;
}

bool host_is_loopback(const std::string& value, std::uint16_t port) {
    std::string host = lower(value);
    // Strip an optional :port suffix. IPv6 is not bound by this server.
    const std::size_t colon = host.rfind(':');
    if (colon != std::string::npos && host.find(':') == colon) {
        const std::string port_text = host.substr(colon + 1);
        if (port_text.empty()) {
            return false;
        }
        unsigned long parsed = 0;
        for (char ch : port_text) {
            if (ch < '0' || ch > '9') {
                return false;
            }
            parsed = parsed * 10 + static_cast<unsigned long>(ch - '0');
            if (parsed > 65535) {
                return false;
            }
        }
        if (parsed != port) {
            return false;
        }
        host.resize(colon);
    }
    return host == "127.0.0.1" || host == "localhost";
}

bool parse_headers(const std::string& header_block, Request& request,
                   std::size_t& content_length, ParseFailure& failure) {
    content_length = 0;
    std::size_t line_start = 0;
    bool first = true;
    while (line_start <= header_block.size()) {
        const std::size_t line_end = header_block.find("\r\n", line_start);
        const std::string line = line_start == header_block.size()
                                     ? std::string{}
                                     : header_block.substr(line_start,
                                                           line_end == std::string::npos
                                                               ? std::string::npos
                                                               : line_end - line_start);
        if (first) {
            first = false;
            const std::size_t first_space = line.find(' ');
            const std::size_t second_space =
                first_space == std::string::npos
                    ? std::string::npos
                    : line.find(' ', first_space + 1);
            if (first_space == std::string::npos || second_space == std::string::npos) {
                failure = {400, "bad_request", "malformed HTTP request line"};
                return false;
            }
            request.method = line.substr(0, first_space);
            request.target = line.substr(first_space + 1,
                                         second_space - first_space - 1);
            const std::string version = line.substr(second_space + 1);
            if (version != "HTTP/1.1" && version != "HTTP/1.0") {
                failure = {400, "bad_request", "unsupported HTTP version"};
                return false;
            }
        } else if (!line.empty()) {
            if (line.front() == ' ' || line.front() == '\t') {
                failure = {400, "bad_request", "folded HTTP headers are not accepted"};
                return false;
            }
            const std::size_t colon = line.find(':');
            if (colon == std::string::npos || colon == 0) {
                failure = {400, "bad_request", "malformed HTTP header"};
                return false;
            }
            std::string name = lower(std::string_view(line).substr(0, colon));
            std::string value = trim(std::string_view(line).substr(colon + 1));
            if (request.headers.find(name) != request.headers.end()) {
                failure = {400, "bad_request", "duplicate HTTP header: " + name};
                return false;
            }
            request.headers.emplace(std::move(name), std::move(value));
        }
        if (line_end == std::string::npos || line_end + 2 > header_block.size()) {
            break;
        }
        line_start = line_end + 2;
        if (line_start == header_block.size()) {
            break;
        }
    }
    const auto transfer = request.headers.find("transfer-encoding");
    if (transfer != request.headers.end() && !transfer->second.empty()) {
        failure = {400, "bad_request", "Transfer-Encoding is not supported"};
        return false;
    }
    const auto expect = request.headers.find("expect");
    if (expect != request.headers.end() && !expect->second.empty()) {
        failure = {417, "expectation_failed", "Expect is not supported"};
        return false;
    }
    const auto length = request.headers.find("content-length");
    if (length != request.headers.end()) {
        if (!parse_content_length(trim(length->second), content_length)) {
            failure = {400, "bad_request", "invalid Content-Length"};
            return false;
        }
    }
    return true;
}

bool parse_request(const std::string& raw, std::uint16_t bound_port,
                   Request& request, ParseFailure& failure) {
    const std::size_t blank = raw.find("\r\n\r\n");
    if (blank == std::string::npos) {
        failure = {400, "bad_request", "incomplete HTTP request headers"};
        return false;
    }
    if (blank > kMaxHeaderBytes) {
        failure = {413, "request_too_large", "HTTP request headers are too large"};
        return false;
    }
    size_t content_length = 0;
    if (!parse_headers(raw.substr(0, blank), request, content_length, failure)) {
        return false;
    }
    const std::size_t body_start = blank + 4;
    if (raw.size() < body_start + content_length) {
        failure = {400, "bad_request", "request body is shorter than Content-Length"};
        return false;
    }
    if (raw.size() > body_start + content_length) {
        failure = {400, "bad_request", "request has bytes beyond Content-Length"};
        return false;
    }
    request.body = raw.substr(body_start, content_length);
    const auto host = request.headers.find("host");
    if (host == request.headers.end() || !host_is_loopback(host->second, bound_port)) {
        failure = {403, "invalid_host", "Host must name the loopback listener"};
        return false;
    }
    if (request.headers.find("origin") != request.headers.end()) {
        failure = {403, "invalid_origin", "cross-origin requests are not accepted"};
        return false;
    }
    return true;
}

bool wait_readable(Socket socket, int timeout_ms) {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(socket, &readable);
    timeval timeout{};
    timeout.tv_sec = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;
#if defined(_WIN32)
    return ::select(0, &readable, nullptr, nullptr, &timeout) > 0;
#else
    return ::select(socket + 1, &readable, nullptr, nullptr, &timeout) > 0;
#endif
}

}  // namespace

int serve(DebugSession& session, ServerConfig config) {
    if (config.token.empty()) {
        std::fprintf(stderr, "krdbg: http requires a non-empty bearer token\n");
        return 2;
    }
#if defined(_WIN32)
    WSADATA winsock{};
    if (::WSAStartup(MAKEWORD(2, 2), &winsock) != 0) {
        std::fprintf(stderr, "krdbg: http: WSAStartup failed\n");
        return 1;
    }
#endif
    const Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listener == kInvalidSocket) {
        std::fprintf(stderr, "krdbg: http: cannot create listening socket\n");
        return 1;
    }
    int reuse = 1;
    (void)::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR,
                      reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(config.port);
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0) {
        std::fprintf(stderr, "krdbg: http: cannot bind 127.0.0.1:%u\n",
                     static_cast<unsigned>(config.port));
        close_socket(listener);
        return 1;
    }
    sockaddr_in bound{};
#if defined(_WIN32)
    int bound_length = sizeof(bound);
#else
    socklen_t bound_length = sizeof(bound);
#endif
    if (::getsockname(listener, reinterpret_cast<sockaddr*>(&bound),
                      &bound_length) != 0) {
        std::fprintf(stderr, "krdbg: http: cannot read bound port\n");
        close_socket(listener);
        return 1;
    }
    const std::uint16_t actual_port = ntohs(bound.sin_port);
    if (::listen(listener, 16) != 0) {
        std::fprintf(stderr, "krdbg: http: cannot listen\n");
        close_socket(listener);
        return 1;
    }
    const std::string ready =
        "{\"url\":\"http://127.0.0.1:" + std::to_string(actual_port) +
        "\",\"token\":\"" + json_escape(config.token) + "\"}";
    std::fprintf(stdout, "KRDBG_HTTP_READY %s\n", ready.c_str());
    std::fflush(stdout);

    std::unique_ptr<detail::Api> api =
        std::make_unique<detail::Api>(session, config);
    for (;;) {
        if (config.idle_tick) {
            config.idle_tick();
        }
        if (!wait_readable(listener, 50)) {
            continue;
        }
        sockaddr_in peer{};
#if defined(_WIN32)
        int peer_length = sizeof(peer);
#else
        socklen_t peer_length = sizeof(peer);
#endif
        const Socket client = ::accept(listener, reinterpret_cast<sockaddr*>(&peer),
                                       &peer_length);
        if (client == kInvalidSocket) {
            continue;
        }
        std::string raw;
        bool header_complete = false;
        char buffer[8192];
        while (!header_complete && raw.size() <= kMaxHeaderBytes + kMaxBodyBytes) {
            const int received = receive_bytes(client, buffer, sizeof(buffer));
            if (received <= 0) {
                break;
            }
            raw.append(buffer, static_cast<std::size_t>(received));
            if (raw.find("\r\n\r\n") != std::string::npos) {
                header_complete = true;
                break;
            }
        }
        if (!header_complete) {
            const detail::Response response = error_response(
                400, "bad_request", "incomplete or oversized HTTP request");
            send_response(client, response);
            close_socket(client);
            continue;
        }
        const std::size_t blank = raw.find("\r\n\r\n");
        // Determine the declared body length before reading the rest. The
        // complete request is parsed once the body has arrived.
        Request header_only;
        ParseFailure failure;
        std::size_t content_length = 0;
        if (!parse_headers(raw.substr(0, blank), header_only, content_length, failure)) {
            send_response(client, error_response(failure.status, failure.code,
                                                 failure.message));
            close_socket(client);
            continue;
        }
        const std::size_t body_start = blank + 4;
        while (raw.size() < body_start + content_length) {
            const int received = receive_bytes(client, buffer, sizeof(buffer));
            if (received <= 0) {
                break;
            }
            raw.append(buffer, static_cast<std::size_t>(received));
            if (raw.size() > body_start + content_length) {
                raw.resize(body_start + content_length);
                break;
            }
        }
        Request request;
        if (!parse_request(raw, actual_port, request, failure)) {
            send_response(client, error_response(failure.status, failure.code,
                                                 failure.message));
            close_socket(client);
            continue;
        }
        const std::string authorization = [&]() {
            const auto found = request.headers.find("authorization");
            return found == request.headers.end() ? std::string{} : found->second;
        }();
        const std::string expected = "Bearer " + config.token;
        if (authorization != expected) {
            send_response(client, error_response(401, "unauthorized",
                                                 "missing or invalid bearer token"));
            close_socket(client);
            continue;
        }
        std::string path;
        std::map<std::string, std::string> query;
        if (!parse_target(request.target, path, query)) {
            send_response(client, error_response(400, "bad_request",
                                                 "invalid request target"));
            close_socket(client);
            continue;
        }
        const detail::Response response =
            api->handle(request.method, path, query, request.body);
        send_response(client, response);
        close_socket(client);
        if (config.idle_tick) {
            config.idle_tick();
        }
    }
}

}  // namespace krdbg::http
