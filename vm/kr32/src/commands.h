#pragma once

// The surface-2 commands besides `run`: `dis` and `size` for a kr32 image. Both
// read a file and print to stdout; neither executes the machine. A failed read is
// a host error (125).

#include <string>

#include "krcm/app/app.h"

namespace kr32 {

[[nodiscard]] krcm::app::Stop run_dis(const std::string& image_path);
[[nodiscard]] krcm::app::Stop run_size(const std::string& image_path);

}  // namespace kr32
