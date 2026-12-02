#pragma once

// The surface-2 commands besides `vm`: `dis` and `size`. Both read an image file
// and print to stdout; neither executes the machine. A failed read or a malformed
// container is a host error (status 125), not a guest status.

#include <cstdint>
#include <string>
#include <vector>

#include "krcm/app/app.h"

namespace kr232 {

[[nodiscard]] krcm::app::Stop run_dis(const std::string& image_path);
[[nodiscard]] krcm::app::Stop run_size(const std::string& image_path);

// The family listing shape used by `--dump disassembly` and by `dis`: an
// eight-digit lowercase address, the encoded instruction bytes as one
// left-justified hex field, two spaces, then the rendered text. kr32's listing
// uses the same fields, so the two machines' dumps read alike.
void print_disassembly(const std::vector<std::uint8_t>& bytes, std::uint32_t base);

}  // namespace kr232
