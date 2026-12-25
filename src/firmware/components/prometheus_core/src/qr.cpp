// Written for this firmware from ISO/IEC 18004: the clauses are named where a number or a rule comes from it.
#include "prometheus/qr.hpp"

#include <cstdlib>
#include <cstring>

namespace prometheus {

namespace {

// Codewords per version with level L, from table 9. All in one block.
struct Version {
  uint8_t data;
  uint8_t correction;
};
constexpr Version kVersions[QrCode::kMaxVersion] = {{19, 7}, {34, 10}, {55, 15}, {80, 20}, {108, 26}};
constexpr int kMaxCorrection = 26;
constexpr int kMaxCodewords = 134;
constexpr size_t kOverhead = 2;  // codewords for the mode, the length and the end of the text

// In the field of 256 elements with the polynomial x^8 + x^4 + x^3 + x^2 + 1.
uint8_t multiply(uint8_t a, uint8_t b) {
  unsigned product = 0;
  for (int bit = 7; bit >= 0; --bit) {
    product = (product << 1) ^ ((product >> 7) * 0x11d);
    if ((b >> bit & 1) != 0) product ^= a;
  }
  return static_cast<uint8_t>(product);
}

// Reed-Solomon, clause 7.5: the remainder of the data divided by (x - 1)(x - 2)(x - 4)..., `count` factors.
void add_correction(uint8_t* codewords, int data, int count) {
  uint8_t divisor[kMaxCorrection] = {};  // without the first coefficient, which is 1
  divisor[count - 1] = 1;
  uint8_t root = 1;
  for (int factor = 0; factor < count; ++factor) {
    for (int i = 0; i < count; ++i) {
      divisor[i] = multiply(divisor[i], root);
      if (i + 1 < count) divisor[i] ^= divisor[i + 1];
    }
    root = multiply(root, 2);
  }
  uint8_t* remainder = codewords + data;
  memset(remainder, 0, static_cast<size_t>(count));
  for (int i = 0; i < data; ++i) {
    const uint8_t factor = codewords[i] ^ remainder[0];
    memmove(remainder, remainder + 1, static_cast<size_t>(count - 1));
    remainder[count - 1] = 0;
    for (int j = 0; j < count; ++j) remainder[j] ^= multiply(divisor[j], factor);
  }
}

// Table 10.
bool mask_bit(int mask, int x, int y) {
  switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
  }
}

// Finds what looks like a finder pattern in a line: dark and light in the ratio 1:1:3:1:1, with 4 light on one side.
class Runs {
 public:
  // `quiet` is the length of the quiet zone, which counts as light. Anything long will do.
  explicit Runs(int quiet) : quiet_(quiet) {}

  // To call with the length of every run of modules with the same colour. Returns the points for the penalty.
  int end(int length, bool dark) {
    if (lengths_[0] == 0) length += quiet_;  // the first one
    memmove(lengths_ + 1, lengths_, sizeof lengths_ - sizeof lengths_[0]);
    lengths_[0] = length;
    const int one = lengths_[1];
    if (dark || one == 0 || lengths_[2] != one || lengths_[3] != 3 * one || lengths_[4] != one || lengths_[5] != one) {
      return 0;
    }
    return (lengths_[0] >= 4 * one ? 40 : 0) + (lengths_[6] >= 4 * one ? 40 : 0);
  }

 private:
  const int quiet_;
  int lengths_[7] = {};  // the last one first
};

}  // namespace

void QrCode::set(int x, int y, bool dark) {
  const uint8_t bit = static_cast<uint8_t>(1u << (index(x, y) % 8));
  uint8_t& byte = modules_[index(x, y) / 8];
  byte = static_cast<uint8_t>(dark ? byte | bit : byte & ~bit);
}

// Whether a module is part of a pattern or the format, and not of the text.
bool QrCode::is_function(int x, int y) const {
  const int far = size_ - 8;  // where the finder patterns on the other side begin, with their light border
  if ((x < 9 && (y < 9 || y >= far)) || (x >= far && y < 9) || x == 6 || y == 6) return true;
  const int alignment = size_ - 7;
  return size_ > 21 && abs(x - alignment) <= 2 && abs(y - alignment) <= 2;
}

// Into a code where everything is light.
void QrCode::draw_patterns() {
  for (int i = 8; i < size_ - 8; i += 2) {
    set(i, 6, true);
    set(6, i, true);
  }
  // Squares in squares. The finder patterns are 7 modules wide, the alignment pattern is 5.
  const auto square = [this](int center_x, int center_y, int radius) {
    for (int y = -radius; y <= radius; ++y) {
      for (int x = -radius; x <= radius; ++x) {
        const int ring = abs(x) > abs(y) ? abs(x) : abs(y);
        set(center_x + x, center_y + y, ring != radius - 1);
      }
    }
  };
  square(3, 3, 3);
  square(size_ - 4, 3, 3);
  square(3, size_ - 4, 3);
  if (size_ > 21) square(size_ - 7, size_ - 7, 2);
}

// Clause 7.7.3: two columns at a time from the right, up and down in turn, around the timing pattern.
void QrCode::draw_codewords(const uint8_t* codewords, int count) {
  int bit = 0;
  bool up = true;
  for (int right = size_ - 1; right > 0; right -= 2) {
    if (right == 6) right = 5;
    for (int i = 0; i < size_; ++i) {
      const int y = up ? size_ - 1 - i : i;
      for (int x = right; x > right - 2; --x) {
        if (is_function(x, y) || bit == 8 * count) continue;  // up to 7 modules at the end stay light
        set(x, y, (codewords[bit / 8] >> (7 - bit % 8) & 1) != 0);
        ++bit;
      }
    }
    up = !up;
  }
}

// Clause 7.9: level L is 01, then the mask and 10 bits of error correction. Twice, in case one is damaged.
void QrCode::draw_format(int mask) {
  const unsigned data = 1u << 3 | static_cast<unsigned>(mask);
  unsigned remainder = data;
  for (int i = 0; i < 10; ++i) remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537);
  const unsigned format = (data << 10 | remainder) ^ 0x5412;
  for (int i = 0; i < 15; ++i) {
    const bool dark = (format >> i & 1) != 0;
    // Around the finder pattern at the top left, without the timing patterns
    if (i < 8) {
      set(8, i < 6 ? i : i + 1, dark);
    } else {
      set(i == 8 ? 7 : 14 - i, 8, dark);
    }
    // Next to the other two
    if (i < 8) {
      set(size_ - 1 - i, 8, dark);
    } else {
      set(8, size_ - 15 + i, dark);
    }
  }
  set(8, size_ - 8, true);
}

// The second time takes it away again.
void QrCode::apply_mask(int mask) {
  for (int y = 0; y < size_; ++y) {
    for (int x = 0; x < size_; ++x) {
      if (!is_function(x, y) && mask_bit(mask, x, y)) set(x, y, !dark(x, y));
    }
  }
}

// Clause 7.8.3: how much there is of what makes a code hard to read.
int QrCode::penalty() const {
  int points = 0;
  int total = 0;
  for (int line = 0; line < size_; ++line) {
    for (int direction = 0; direction < 2; ++direction) {
      const bool vertical = direction != 0;
      Runs runs(size_);
      bool last = false;
      int run = 0;
      for (int i = 0; i < size_; ++i) {
        const bool now = vertical ? dark(line, i) : dark(i, line);
        if (now != last) {
          points += runs.end(run, last);
          run = 0;
          last = now;
        }
        ++run;
        // 5 in a row, and each one after them
        if (run >= 5) points += run == 5 ? 3 : 1;
        if (vertical) continue;
        total += now ? 1 : 0;
        // Squares of 2 by 2
        if (line > 0 && i > 0 && now == dark(i - 1, line) && now == dark(i, line - 1) && now == dark(i - 1, line - 1)) {
          points += 3;
        }
      }
      if (last) {
        points += runs.end(run, true);
        run = 0;
      }
      points += runs.end(run + size_, false);
    }
  }
  // 10 for every 5% away from as many dark as light ones
  const int modules = size_ * size_;
  return points + abs(20 * total - 10 * modules) / modules * 10;
}

bool QrCode::encode(const char* text, size_t length) {
  size_ = 0;
  memset(modules_, 0, sizeof modules_);
  int version = 0;
  while (version < kMaxVersion && length + kOverhead > kVersions[version].data) ++version;
  if (version == kMaxVersion) return false;
  const int data = kVersions[version].data;
  const int correction = kVersions[version].correction;
  size_ = 21 + 4 * version;

  // Clause 7.4: 4 bits for byte mode, 8 for the length, the text, 4 for the end. So every byte is on two codewords.
  uint8_t codewords[kMaxCodewords] = {};
  codewords[0] = static_cast<uint8_t>(0x40 | length >> 4);
  codewords[1] = static_cast<uint8_t>(length << 4);
  for (size_t i = 0; i < length; ++i) {
    const uint8_t byte = static_cast<uint8_t>(text[i]);
    codewords[i + 1] = static_cast<uint8_t>(codewords[i + 1] | byte >> 4);
    codewords[i + 2] = static_cast<uint8_t>(byte << 4);
  }
  uint8_t padding = 0xec;
  for (size_t i = length + kOverhead; i < static_cast<size_t>(data); ++i) {
    codewords[i] = padding;
    padding ^= 0xec ^ 0x11;
  }
  add_correction(codewords, data, correction);

  draw_patterns();
  draw_codewords(codewords, data + correction);
  int best = 0;
  int fewest = 0;
  for (int mask = 0; mask < 8; ++mask) {
    apply_mask(mask);
    draw_format(mask);
    const int points = penalty();
    apply_mask(mask);
    if (mask == 0 || points < fewest) {
      best = mask;
      fewest = points;
    }
  }
  apply_mask(best);
  draw_format(best);
  return true;
}

}  // namespace prometheus
