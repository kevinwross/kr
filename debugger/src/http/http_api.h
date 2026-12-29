#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "krdbg/http.h"

namespace krdbg::http::detail {

struct Response {
    int status = 200;
    std::string content_type = "application/json; charset=utf-8";
    std::string body;
};

// One serialized JSON API over a DebugSession. The server owns one Api and
// calls handle() in request order; no method is safe to call concurrently.
class Api {
public:
    Api(DebugSession& session, const ServerConfig& config);
    ~Api();
    Api(const Api&) = delete;
    Api& operator=(const Api&) = delete;

    Response handle(std::string_view method, std::string_view path,
                    const std::map<std::string, std::string>& query,
                    std::string_view body);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace krdbg::http::detail
