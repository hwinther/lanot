// Output of one connection that the socket has not taken yet.
#pragma once

#include <cstddef>

#include "prometheus/server_limits.hpp"

namespace prometheus {

class SendBuffer {
 public:
  char* data() { return data_; }
  static constexpr size_t capacity() { return kMaxReply; }
  // Queues data()[begin, end). Only when nothing is pending.
  void set(size_t begin, size_t end) {
    begin_ = begin;
    end_ = end;
  }
  void clear() { begin_ = end_ = 0; }
  bool pending() const { return begin_ != end_; }
  // Sends what the socket takes. False when the connection is gone.
  bool flush(int fd);

 private:
  size_t begin_ = 0;
  size_t end_ = 0;
  char data_[kMaxReply];
};

}  // namespace prometheus
