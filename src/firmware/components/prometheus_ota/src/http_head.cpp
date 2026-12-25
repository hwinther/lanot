#include "prometheus_ota/http_head.hpp"

#include <cstring>

namespace prometheus::ota {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; }

// Moves `text` behind `prefix`, which is in lower case.
bool skip(const char*& text, const char* prefix) {
  const char* p = text;
  for (; *prefix != '\0'; ++prefix, ++p) {
    if (lower(*p) != *prefix) return false;
  }
  text = p;
  return true;
}

bool number(const char*& text, uint32_t& out) {
  const char* start = text;
  out = 0;
  while (*text >= '0' && *text <= '9') {
    if (text - start == 9) return false;
    out = out * 10 + static_cast<uint32_t>(*text++ - '0');
  }
  return text != start;
}

}  // namespace

size_t HttpHead::feed(const char* data, size_t length) {
  size_t used = 0;
  while (used < length && state_ == State::kMore) {
    const char c = data[used++];
    if (++total_ > kMaxHead || c == '\0') {
      state_ = State::kBad;
    } else if (c == '\n') {
      end_line();
    } else if (line_length_ < sizeof line_ - 1) {
      line_[line_length_++] = c;
    } else {
      cut_ = true;
    }
  }
  return used;
}

void HttpHead::end_line() {
  if (line_length_ > 0 && line_[line_length_ - 1] == '\r') --line_length_;
  line_[line_length_] = '\0';
  if (status == 0) {
    const char* p = line_;
    uint32_t code = 0;
    if (!skip(p, "http/1.") || (*p != '0' && *p != '1') || *++p != ' ' || !number(++p, code) || code < 100 ||
        code > 999) {
      state_ = State::kBad;
      return;
    }
    status = static_cast<int>(code);
  } else if (line_length_ == 0) {
    state_ = State::kDone;
  } else if (!read_header()) {
    state_ = State::kBad;
  }
  line_length_ = 0;
  cut_ = false;
}

bool HttpHead::read_header() {
  const char* p = line_;
  const bool is_length = skip(p, "content-length:");
  const bool is_range = !is_length && skip(p, "content-range:");
  if (!is_length && !is_range) {
    if (skip(p, "transfer-encoding:")) encoded = true;
    return true;
  }
  if (cut_) return false;
  while (*p == ' ' || *p == '\t') ++p;
  if (is_length) {
    uint32_t value = 0;
    if (!number(p, value) || (has_length && value != length)) return false;
    length = value;
    has_length = true;
  } else {
    if (has_range || !skip(p, "bytes ") || !number(p, range_first) || *p++ != '-' || !number(p, range_last) ||
        *p++ != '/' || !number(p, range_total) || range_first > range_last || range_last >= range_total) {
      return false;
    }
    has_range = true;
  }
  while (*p == ' ' || *p == '\t') ++p;
  return *p == '\0';
}

}  // namespace prometheus::ota
