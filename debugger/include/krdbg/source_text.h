#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// Source text read from disk is presented the same way on every host. The
// repository's line-ending policy is LF, but a working tree checked out before
// that policy can still carry CRLF, and the text-mode C runtime strips CR on
// Windows but not on Linux. Both readers therefore normalize explicitly: a
// rendered source line and a DAP `source` response never depend on the host or
// on which side of the policy the checkout sits.
namespace krdbg {

// Strips one trailing carriage return from a line produced by getline.
inline void strip_source_line_cr(std::string& line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
}

// Folds CRLF and lone CR to LF. Used for the raw text a DAP `source` request
// serves, so the JSON content is checkout-independent.
[[nodiscard]] inline std::string normalized_source_text(std::string_view text) {
    std::string normalized;
    normalized.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '\r') {
            if (index + 1 < text.size() && text[index + 1] == '\n') {
                continue;
            }
            normalized.push_back('\n');
            continue;
        }
        normalized.push_back(text[index]);
    }
    return normalized;
}

}  // namespace krdbg
