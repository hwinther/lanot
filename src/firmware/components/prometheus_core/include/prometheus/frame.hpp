// Frame parser for UDP, TCP and serial: the Buffer class in the Python version.
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/limits.hpp"

namespace prometheus {

// Points into the parser and is valid until the next call. Not zero terminated.
struct Frame {
  const char* command;
  size_t command_length;
  const char* args;
  size_t args_length;
};

// A frame is `command \r arguments \n`. Use one parser per client, and give it each read or datagram:
//
//   while (parser.next(data, length, frame)) handle(frame);
//
// Input may be split anywhere. A frame waits for its \n, with one exception: when the input ends right
// after the \r, the command runs at once without arguments, for clients that never send \n. A line without
// \r is not a command and is dropped.
class FrameParser {
 public:
  // Consumes input until a frame is complete; false when the input is used up.
  bool next(const char*& data, size_t& length, Frame& frame);

  // Lines that were too long and have been dropped.
  uint32_t dropped() const { return dropped_; }

 private:
  static constexpr size_t kNone = static_cast<size_t>(-1);
  void clear();
  void emit(Frame& frame);

  char buffer_[kMaxFrame];
  size_t length_ = 0;
  size_t end_ = kNone;  // position of the first \r
  bool overflow_ = false;
  bool emitted_ = false;
  uint32_t dropped_ = 0;
};

}  // namespace prometheus
