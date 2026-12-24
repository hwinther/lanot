#include "prometheus/frame.hpp"

namespace prometheus {

void FrameParser::clear() {
  length_ = 0;
  end_ = kNone;
  overflow_ = false;
  emitted_ = false;
}

void FrameParser::emit(Frame& frame) {
  frame.command = buffer_;
  frame.command_length = end_;
  frame.args = buffer_ + end_ + 1;
  frame.args_length = length_ - end_ - 1;
  emitted_ = true;  // the buffer is in use until the next call
}

bool FrameParser::next(const char*& data, size_t& length, Frame& frame) {
  if (emitted_) clear();
  while (length > 0) {
    const char c = *data++;
    --length;
    if (c == '\n') {
      if (!overflow_ && end_ != kNone) {
        emit(frame);
        return true;
      }
      if (overflow_) ++dropped_;
      clear();  // an empty line, or one without \r, which is not a command
      continue;
    }
    if (overflow_) continue;
    if (length_ == kMaxFrame) {
      overflow_ = true;
      continue;
    }
    if (c == '\r' && end_ == kNone) end_ = length_;
    buffer_[length_++] = c;
  }
  if (overflow_ || length_ == 0 || end_ != length_ - 1) return false;
  emit(frame);  // ends right after the \r
  return true;
}

}  // namespace prometheus
