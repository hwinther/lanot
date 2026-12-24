#include "prometheus/url_decode.hpp"

#include <cstring>

#include "prometheus/args.hpp"

namespace prometheus {

namespace {

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// `text` is valid UTF-8, where U+0080 to U+009F are 0xC2 and the number itself.
bool has_control(const char* text, size_t length) {
  unsigned char previous = 0;
  for (size_t i = 0; i < length; ++i) {
    const unsigned char byte = static_cast<unsigned char>(text[i]);
    if (byte < 0x20 || byte == 0x7F || (previous == 0xC2 && byte < 0xA0)) return true;
    previous = byte;
  }
  return false;
}

}  // namespace

bool url_decode(char* text) {
  const char* in = strchr(text, '%');
  if (in == nullptr) return valid_utf8(text, strlen(text));
  char* out = text + (in - text);
  while (*in != '\0') {
    if (*in != '%') {
      *out++ = *in++;
      continue;
    }
    const int high = hex_digit(in[1]);
    const int low = high >= 0 ? hex_digit(in[2]) : -1;
    if (low < 0) return false;
    *out++ = static_cast<char>(high * 16 + low);
    in += 3;
  }
  // The length counts, not the first zero: %00 is a control character, not the end
  const size_t length = static_cast<size_t>(out - text);
  *out = '\0';
  return valid_utf8(text, length) && !has_control(text, length);
}

}  // namespace prometheus
