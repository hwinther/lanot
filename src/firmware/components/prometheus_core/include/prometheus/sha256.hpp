// SHA-256 (FIPS 180-4) and HMAC-SHA-256 (RFC 2104), for signed commands. Small rather than fast, and the same code on
// every chip and in the host tests: the two SDKs have different versions of mbedTLS with different interfaces.
#pragma once

#include <cstddef>
#include <cstdint>

namespace prometheus {

class Sha256 {
 public:
  static constexpr size_t kSize = 32;
  static constexpr size_t kBlock = 64;

  Sha256() { reset(); }
  void reset();
  void update(const void* data, size_t length);
  // Call reset() before using the object again.
  void finish(uint8_t (&digest)[kSize]);

 private:
  void compress();

  uint32_t state_[8];
  uint64_t length_;
  uint8_t block_[kBlock];
};

class HmacSha256 {
 public:
  static constexpr size_t kSize = Sha256::kSize;

  // `key` must stay valid until finish().
  HmacSha256(const uint8_t* key, size_t key_length) : key_(key), key_length_(key_length) { start(0x36); }
  void update(const void* data, size_t length) { hash_.update(data, length); }
  void finish(uint8_t (&mac)[kSize]);

 private:
  void start(uint8_t pad);

  const uint8_t* key_;
  size_t key_length_;
  Sha256 hash_;
};

// Takes the same time wherever the difference is.
bool equal_constant_time(const uint8_t* a, const uint8_t* b, size_t length);

}  // namespace prometheus
