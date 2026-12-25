// Reads the head of an HTTP request, with fixed limits. Of the headers only If-None-Match is kept.
#pragma once

#include <cstddef>

#include "prometheus/server_limits.hpp"

namespace prometheus {

class HttpRequest {
 public:
  enum class State { kLine, kHeaders, kDone, kError };

  // Returns how many bytes were used; the rest is after the head, or after an error.
  size_t consume(const char* data, size_t length);
  void reset();

  State state() const { return state_; }
  bool started() const { return length_ > 0 || state_ != State::kLine; }
  // The request line is there, and the input so far ends with a complete line.
  bool between_headers() const { return state_ == State::kHeaders && line_length_ == 0; }
  // The status for kError: 400, 405, 414, 431 or 505.
  int error() const { return error_; }
  // Without the leading slash, as JsonApi wants it. Valid from kHeaders on.
  const char* target() const { return line_ + target_; }
  size_t target_length() const { return target_length_; }
  // HEAD instead of GET. Valid from kHeaders on.
  bool is_head() const { return is_head_; }
  // The header If-None-Match with its name, cut off if it is long, or "". Valid in kDone.
  const char* condition() const { return has_condition_ ? header_ : ""; }

 private:
  void parse_line();
  void end_header();
  void fail(int status) {
    state_ = State::kError;
    error_ = status;
  }

  State state_ = State::kLine;
  int error_ = 0;
  size_t length_ = 0;  // of the request line
  size_t target_ = 0;
  size_t target_length_ = 0;
  size_t header_bytes_ = 0;
  size_t line_length_ = 0;  // of the current header, without \r
  bool is_head_ = false;
  bool has_condition_ = false;  // header_ is If-None-Match and stays; until then it is the start of the current header
  char header_[48];             // the name, and one ETag as this server writes them
  char line_[kMaxRequestLine];
};

}  // namespace prometheus
