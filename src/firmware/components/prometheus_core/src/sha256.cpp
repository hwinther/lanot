#include "prometheus/sha256.hpp"

#include <cstring>

namespace prometheus {

namespace {

constexpr uint32_t kRound[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

constexpr uint32_t rotate(uint32_t x, unsigned n) { return x >> n | x << (32 - n); }

void put(uint8_t* out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}

}  // namespace

void Sha256::reset() {
  static constexpr uint32_t kStart[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                         0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(state_, kStart, sizeof state_);
  length_ = 0;
}

void Sha256::compress() {
  uint32_t w[16];  // the last 16 words of the message schedule, which saves 192 bytes of stack
  for (int i = 0; i < 16; ++i) {
    const uint8_t* in = block_ + 4 * i;
    w[i] = static_cast<uint32_t>(in[0]) << 24 | static_cast<uint32_t>(in[1]) << 16 | static_cast<uint32_t>(in[2]) << 8 |
           in[3];
  }
  uint32_t s[8];
  memcpy(s, state_, sizeof s);
  for (int i = 0; i < 64; ++i) {
    uint32_t& word = w[i & 15];
    if (i >= 16) {
      const uint32_t a = w[(i + 1) & 15];
      const uint32_t b = w[(i + 14) & 15];
      word += w[(i + 9) & 15] + (rotate(a, 7) ^ rotate(a, 18) ^ a >> 3) + (rotate(b, 17) ^ rotate(b, 19) ^ b >> 10);
    }
    const uint32_t t1 = s[7] + (rotate(s[4], 6) ^ rotate(s[4], 11) ^ rotate(s[4], 25)) +
                        ((s[4] & s[5]) ^ (~s[4] & s[6])) + kRound[i] + word;
    const uint32_t t2 = (rotate(s[0], 2) ^ rotate(s[0], 13) ^ rotate(s[0], 22)) +
                        ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
    memmove(s + 1, s, 7 * sizeof s[0]);
    s[4] += t1;
    s[0] = t1 + t2;
  }
  for (int i = 0; i < 8; ++i) state_[i] += s[i];
}

void Sha256::update(const void* data, size_t length) {
  const auto* in = static_cast<const uint8_t*>(data);
  while (length > 0) {
    const size_t used = static_cast<size_t>(length_ % kBlock);
    const size_t part = length < kBlock - used ? length : kBlock - used;
    memcpy(block_ + used, in, part);
    in += part;
    length -= part;
    length_ += part;
    if (used + part == kBlock) compress();
  }
}

void Sha256::finish(uint8_t (&digest)[kSize]) {
  const uint64_t bits = length_ * 8;
  const uint8_t one = 0x80;
  const uint8_t zero = 0;
  update(&one, 1);
  while (length_ % kBlock != kBlock - 8) update(&zero, 1);
  uint8_t size[8];
  put(size, static_cast<uint32_t>(bits >> 32));
  put(size + 4, static_cast<uint32_t>(bits));
  update(size, sizeof size);
  for (int i = 0; i < 8; ++i) put(digest + 4 * i, state_[i]);
}

void HmacSha256::start(uint8_t pad) {
  uint8_t block[Sha256::kBlock] = {};
  if (key_length_ > sizeof block) {
    uint8_t digest[kSize];
    hash_.reset();
    hash_.update(key_, key_length_);
    hash_.finish(digest);
    memcpy(block, digest, sizeof digest);
  } else if (key_length_ > 0) {
    memcpy(block, key_, key_length_);
  }
  for (uint8_t& byte : block) byte ^= pad;
  hash_.reset();
  hash_.update(block, sizeof block);
}

void HmacSha256::finish(uint8_t (&mac)[kSize]) {
  uint8_t inner[kSize];
  hash_.finish(inner);
  start(0x5c);
  hash_.update(inner, sizeof inner);
  hash_.finish(mac);
}

bool equal_constant_time(const uint8_t* a, const uint8_t* b, size_t length) {
  volatile uint8_t difference = 0;
  for (size_t i = 0; i < length; ++i) difference = static_cast<uint8_t>(difference | (a[i] ^ b[i]));
  return difference == 0;
}

}  // namespace prometheus
