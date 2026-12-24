// Decides whether a new image works well enough to keep. The README tells the rule and why. No platform dependencies.
#pragma once

#include <cstdint>

#include "lanot/lanot_net.h"

namespace prometheus::ota {

class ImageCheck {
 public:
  static constexpr uint32_t kFallbackSeconds = 600;

  // Call it about once a second. `serving`: the servers have their ports open. Returns the reason to keep the image, or
  // nullptr as long as there is none.
  const char* update(const lanot_net_status_t& status, bool serving, uint32_t uptime_seconds);

 private:
  bool setup_worked_ = false;
  bool network_seen_ = false;  // it answered at least once, and this image did not get onto it
};

}  // namespace prometheus::ota
