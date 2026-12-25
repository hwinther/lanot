// QR codes with a short text, for a small display. Only what that needs: versions 1 to 5, error correction level L and
// byte mode. Each of these versions has one block of codewords and at most one alignment pattern, which keeps this small.
#pragma once

#include <cstddef>
#include <cstdint>

namespace prometheus {

class QrCode {
 public:
  static constexpr int kMaxVersion = 5;
  static constexpr int kMaxSize = 17 + 4 * kMaxVersion;
  static constexpr size_t kMaxText = 106;

  // Makes the smallest code that holds the text. False when it is longer than kMaxText; there is no code then.
  bool encode(const char* text, size_t length);

  // The number of modules, the squares of the code, on a side. 0 without a code. The quiet zone is not part of it.
  int size() const { return size_; }
  // Whether a module is dark. Outside of the code everything is light.
  bool dark(int x, int y) const {
    return x >= 0 && y >= 0 && x < size_ && y < size_ && (modules_[index(x, y) / 8] >> (index(x, y) % 8) & 1) != 0;
  }

 private:
  size_t index(int x, int y) const { return static_cast<size_t>(y * size_ + x); }
  void set(int x, int y, bool dark);
  bool is_function(int x, int y) const;
  void draw_patterns();
  void draw_codewords(const uint8_t* codewords, int count);
  void draw_format(int mask);
  void apply_mask(int mask);
  int penalty() const;

  int size_ = 0;
  uint8_t modules_[(kMaxSize * kMaxSize + 7) / 8] = {};
};

}  // namespace prometheus
