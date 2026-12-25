// The web UI that was built into this image, see CMakeLists.txt. Not in the host build.
#pragma once

#include "prometheus/server_options.hpp"

namespace prometheus {

// Empty, with a line in the log, when the image was built without it.
WebPage embedded_page();

}  // namespace prometheus
