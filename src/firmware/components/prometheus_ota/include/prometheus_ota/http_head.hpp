// Reads the head of an HTTP answer, and only what an update needs from it. No platform dependencies.
#pragma once

#include <cstddef>
#include <cstdint>

namespace prometheus::ota {

class HttpHead {
 public:
  enum class State { kMore, kDone, kBad };

  // Takes the next bytes of the answer and returns how many belong to the head. The rest is the body.
  size_t feed(const char* data, size_t length);
  State state() const { return state_; }

  int status = 0;
  bool has_length = false;  // Content-Length
  uint32_t length = 0;
  bool has_range = false;  // Content-Range: bytes first-last/total
  uint32_t range_first = 0;
  uint32_t range_last = 0;
  uint32_t range_total = 0;
  bool encoded = false;  // a Transfer-Encoding, chunked for one: the body is not the file

 private:
  static constexpr size_t kMaxHead = 4096;
  void end_line();
  bool read_header();

  State state_ = State::kMore;
  size_t total_ = 0;
  size_t line_length_ = 0;
  bool cut_ = false;  // the line is longer than line_
  char line_[96];
};

}  // namespace prometheus::ota
