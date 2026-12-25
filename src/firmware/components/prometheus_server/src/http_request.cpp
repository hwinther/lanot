#include "prometheus/http_request.hpp"

#include <strings.h>

#include <algorithm>
#include <cstring>

namespace prometheus {

void HttpRequest::reset() {
  state_ = State::kLine;
  error_ = 0;
  length_ = target_ = target_length_ = header_bytes_ = line_length_ = 0;
  is_head_ = has_condition_ = false;
}

void HttpRequest::parse_line() {
  if (length_ > 0 && line_[length_ - 1] == '\r') --length_;
  if (length_ == 0) return;  // empty lines before a request are allowed

  const char* end = line_ + length_;
  const char* space = static_cast<const char*>(memchr(line_, ' ', length_));
  if (space == nullptr || space == line_) return fail(400);
  const char* target = space + 1;
  const char* target_end = static_cast<const char*>(memchr(target, ' ', static_cast<size_t>(end - target)));
  if (target_end == nullptr) return fail(400);
  const char* version = target_end + 1;
  if (end - version != 8 || memcmp(version, "HTTP/", 5) != 0) return fail(400);
  if (memcmp(version + 5, "1.", 2) != 0) return fail(505);
  is_head_ = space - line_ == 4 && memcmp(line_, "HEAD", 4) == 0;
  if (!is_head_ && (space - line_ != 3 || memcmp(line_, "GET", 3) != 0)) return fail(405);
  if (*target != '/') return fail(400);

  target_ = static_cast<size_t>(target + 1 - line_);
  target_length_ = static_cast<size_t>(target_end - target - 1);
  state_ = State::kHeaders;
}

void HttpRequest::end_header() {
  static const char kName[] = "If-None-Match:";
  if (has_condition_) return;
  header_[std::min(line_length_, sizeof header_ - 1)] = '\0';
  has_condition_ = strncasecmp(header_, kName, sizeof kName - 1) == 0;
}

size_t HttpRequest::consume(const char* data, size_t length) {
  size_t used = 0;
  while (used < length && state_ == State::kLine) {
    const char c = data[used++];
    if (c == '\n') {
      parse_line();
    } else if (length_ == kMaxRequestLine) {
      fail(414);
    } else {
      line_[length_++] = c;
    }
  }
  while (used < length && state_ == State::kHeaders) {
    const char c = data[used++];
    if (++header_bytes_ > kMaxRequestHeaders) {
      fail(431);
    } else if (c == '\n') {
      if (line_length_ == 0) {
        state_ = State::kDone;
      } else {
        end_header();
      }
      line_length_ = 0;
    } else if (c != '\r') {
      if (!has_condition_ && line_length_ < sizeof header_ - 1) header_[line_length_] = c;
      ++line_length_;
    }
  }
  return used;
}

}  // namespace prometheus
