// Where text output goes. Servers implement TextSink on top of a send buffer.
#pragma once

#include <cstddef>
#include <cstring>

namespace prometheus {

class TextSink {
 public:
  // Called with the core lock held, often with a few bytes at a time: collect the data, and do not
  // block on a slow client here.
  virtual void write(const char* data, size_t length) = 0;

  void write(const char* text) { write(text, strlen(text)); }

 protected:
  ~TextSink() = default;
};

// Writes to a caller-provided buffer and keeps it zero terminated. Output that does not fit is dropped.
class BufferSink : public TextSink {
 public:
  BufferSink(char* buffer, size_t capacity) : buffer_(buffer), capacity_(capacity) { clear(); }

  using TextSink::write;
  void write(const char* data, size_t length) override {
    if (overflowed_ || length >= capacity_ - length_) {
      overflowed_ = true;
      return;
    }
    memcpy(buffer_ + length_, data, length);
    length_ += length;
    buffer_[length_] = '\0';
  }

  void clear() {
    length_ = 0;
    overflowed_ = capacity_ == 0;
    if (capacity_ != 0) buffer_[0] = '\0';
  }
  const char* data() const { return buffer_; }
  size_t length() const { return length_; }
  bool overflowed() const { return overflowed_; }

 private:
  char* buffer_;
  size_t capacity_;
  size_t length_ = 0;
  bool overflowed_ = false;
};

}  // namespace prometheus
