#pragma once

// The surface-2 commands besides `vm`: `dis` and `size` for a `K216` image. Both
// read an image file and print to stdout; neither executes the machine. A failed
// read or a malformed container is a host error (status 125).

#include <string>

#include "krcm/app/app.h"

namespace kr216 {

[[nodiscard]] krcm::app::Stop run_dis(const std::string& image_path);
[[nodiscard]] krcm::app::Stop run_size(const std::string& image_path);

}  // namespace kr216
