#include "prometheus/rate_limiter.hpp"

#include <algorithm>

namespace prometheus {

RateLimiter::Bucket& RateLimiter::find(uint32_t address, uint32_t now) {
  Bucket* chosen = &buckets_[0];
  for (Bucket& bucket : buckets_) {
    if (bucket.used && bucket.address == address) return bucket;
    if (chosen->used && (!bucket.used || now - bucket.updated > now - chosen->updated)) chosen = &bucket;
  }
  chosen->address = address;
  chosen->updated = now;
  chosen->tokens = burst_ * 1000;
  chosen->used = true;
  chosen->refusing = false;
  return *chosen;
}

bool RateLimiter::allow(uint32_t address, uint32_t now, bool* first_refusal) {
  *first_refusal = false;
  if (per_second_ == 0) return true;
  Bucket& bucket = find(address, now);
  // One attempt per second is one thousandth per millisecond
  const uint64_t gained = static_cast<uint64_t>(now - bucket.updated) * per_second_;
  bucket.tokens = static_cast<uint32_t>(std::min<uint64_t>(bucket.tokens + gained, static_cast<uint64_t>(burst_) * 1000));
  bucket.updated = now;
  if (bucket.tokens >= 1000) {
    bucket.tokens -= 1000;
    bucket.refusing = false;
    return true;
  }
  *first_refusal = !bucket.refusing;
  bucket.refusing = true;
  return false;
}

}  // namespace prometheus
