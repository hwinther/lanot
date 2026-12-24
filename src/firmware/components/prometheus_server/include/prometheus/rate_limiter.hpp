// How often each client address may try something. Fixed size, no sockets.
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/server_limits.hpp"

namespace prometheus {

// A bucket of `burst` attempts per address that fills up again with `per_second`. When there are more addresses than
// places, the one heard from least recently is forgotten and starts with a full bucket, so someone who can fake the
// sender of datagrams gets around it.
class RateLimiter {
 public:
  // `per_second` 0 allows everything.
  RateLimiter(uint32_t per_second, uint32_t burst) : per_second_(per_second), burst_(burst > 0 ? burst : 1) {}

  // Counts an attempt and tells whether it is allowed. `now` is in milliseconds and may wrap around.
  // `first_refusal` is set when the address was within the limit until now, for logging it once.
  bool allow(uint32_t address, uint32_t now, bool* first_refusal);

 private:
  struct Bucket {
    uint32_t address = 0;
    uint32_t updated = 0;
    uint32_t tokens = 0;  // in thousandths
    bool used = false;
    bool refusing = false;
  };
  Bucket& find(uint32_t address, uint32_t now);

  const uint32_t per_second_;
  const uint32_t burst_;
  Bucket buckets_[kClientAddresses];
};

}  // namespace prometheus
