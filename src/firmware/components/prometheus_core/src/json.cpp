#include "prometheus/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace prometheus {

namespace {
constexpr uint32_t kReplacement = 0xFFFD;
}

void JsonEscaper::put(TextSink& sink, uint32_t code) {
  char text[16];
  int length = 0;
  switch (code) {
    case '"': length = snprintf(text, sizeof text, "\\\""); break;
    case '\\': length = snprintf(text, sizeof text, "\\\\"); break;
    case '\n': length = snprintf(text, sizeof text, "\\n"); break;
    case '\r': length = snprintf(text, sizeof text, "\\r"); break;
    case '\t': length = snprintf(text, sizeof text, "\\t"); break;
    case '\f': length = snprintf(text, sizeof text, "\\f"); break;
    case '\b': length = snprintf(text, sizeof text, "\\b"); break;
    default:
      if (code >= 0x20 && code < 0x7F) {
        text[0] = static_cast<char>(code);
        length = 1;
      } else if (code < 0x10000) {
        length = snprintf(text, sizeof text, "\\u%04x", static_cast<unsigned>(code));
      } else {
        const unsigned offset = static_cast<unsigned>(code - 0x10000);
        length = snprintf(text, sizeof text, "\\u%04x\\u%04x", 0xD800 + (offset >> 10), 0xDC00 + (offset & 0x3FF));
      }
  }
  sink.write(text, static_cast<size_t>(length));
}

void JsonEscaper::write(TextSink& sink, const char* data, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    const uint8_t byte = static_cast<uint8_t>(data[i]);
    if (pending_ != 0) {
      if ((byte & 0xC0) == 0x80) {
        code_ = (code_ << 6) | (byte & 0x3F);
        if (--pending_ == 0) {
          const bool valid = code_ >= minimum_ && code_ <= 0x10FFFF && !(code_ >= 0xD800 && code_ <= 0xDFFF);
          put(sink, valid ? code_ : kReplacement);
        }
        continue;
      }
      pending_ = 0;
      put(sink, kReplacement);
    }
    if (byte < 0x80) {
      put(sink, byte);
    } else if ((byte & 0xE0) == 0xC0) {
      code_ = byte & 0x1F;
      minimum_ = 0x80;
      pending_ = 1;
    } else if ((byte & 0xF0) == 0xE0) {
      code_ = byte & 0x0F;
      minimum_ = 0x800;
      pending_ = 2;
    } else if ((byte & 0xF8) == 0xF0) {
      code_ = byte & 0x07;
      minimum_ = 0x10000;
      pending_ = 3;
    } else {
      put(sink, kReplacement);
    }
  }
}

void JsonEscaper::finish(TextSink& sink) {
  if (pending_ != 0) put(sink, kReplacement);
  pending_ = 0;
}

void write_json_string(TextSink& sink, const char* text) {
  JsonEscaper escaper;
  sink.write("\"", 1);
  escaper.write(sink, text, strlen(text));
  escaper.finish(sink);
  sink.write("\"", 1);
}

void format_double(char (&buffer)[kDoubleSize], double value) {
  if (std::isnan(value)) {
    strcpy(buffer, "nan");
    return;
  }
  if (std::isinf(value)) {
    strcpy(buffer, value < 0 ? "-inf" : "inf");
    return;
  }

  // d.ddde[+-]xx with as few digits as possible; 17 are always enough
  char scientific[kDoubleSize];
  for (int precision = 0; precision <= 16; ++precision) {
    snprintf(scientific, sizeof scientific, "%.*e", precision, value);
    if (strtod(scientific, nullptr) == value) break;
  }
  char* mark = strchr(scientific, 'e');
  const int exponent = atoi(mark + 1);
  if (exponent < -4 || exponent >= 16) {
    strcpy(buffer, scientific);
    return;
  }

  *mark = '\0';
  char digits[kDoubleSize];
  int count = 0;
  char* out = buffer;
  for (const char* p = scientific; *p != '\0'; ++p) {
    if (*p == '-') {
      *out++ = '-';
    } else if (*p != '.') {
      digits[count++] = *p;
    }
  }
  if (exponent < 0) {
    *out++ = '0';
    *out++ = '.';
    for (int i = -1; i > exponent; --i) *out++ = '0';
    for (int i = 0; i < count; ++i) *out++ = digits[i];
  } else {
    for (int i = 0; i <= exponent; ++i) *out++ = i < count ? digits[i] : '0';
    *out++ = '.';
    if (count <= exponent + 1) *out++ = '0';
    for (int i = exponent + 1; i < count; ++i) *out++ = digits[i];
  }
  *out = '\0';
}

}  // namespace prometheus
