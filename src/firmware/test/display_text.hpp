// Reads the text on a fake SSD1306 of 128 by 64 pixels.
#pragma once

#include <cstring>
#include <string>

#include "fake_devices.hpp"

extern "C" const uint8_t driver_font8x8[96][8];

// The last picture that was sent; empty when there is none.
inline Bytes last_picture(const FakeTalker& display) {
  for (size_t i = display.written.size(); i-- > 0;) {
    const Bytes& data = display.written[i];
    if (data.size() == 1025 && data[0] == 0x40) return Bytes(data.begin() + 1, data.end());
  }
  return {};
}

inline size_t picture_count(const FakeTalker& display) {
  size_t count = 0;
  for (const Bytes& data : display.written) count += data.size() == 1025 ? 1 : 0;
  return count;
}

// The characters from (x, y) to the right edge, without the spaces at the end. '?' is something that is no character.
inline std::string text_at(const Bytes& picture, int x, int y) {
  std::string text;
  if (picture.size() != 1024) return text;
  for (; x + 8 <= 128; x += 8) {
    uint8_t columns[8] = {};
    for (int column = 0; column < 8; ++column) {
      for (int row = 0; row < 8 && y + row < 64; ++row) {
        const int line = y + row;
        if ((picture[static_cast<size_t>(line / 8 * 128 + x + column)] >> (line % 8) & 1) != 0) {
          columns[column] = static_cast<uint8_t>(columns[column] | 1u << row);
        }
      }
    }
    char found = '?';
    for (int code = 0; code < 96 && found == '?'; ++code) {
      if (memcmp(driver_font8x8[code], columns, 8) == 0) found = static_cast<char>(32 + code);
    }
    text += found;
  }
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}
