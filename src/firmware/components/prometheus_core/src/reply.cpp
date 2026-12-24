#include "prometheus/reply.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdio>

namespace prometheus {

bool Reply::open() {
  if (muted_ || state_ != State::kEmpty) return false;
  if (format_ == ReplyFormat::kJson) {
    if (callback_ != nullptr) {
      sink_.write(callback_);
      sink_.write("(");
    }
    sink_.write("{\"value\": ");
  }
  return true;
}

void Reply::close() {
  if (format_ == ReplyFormat::kJson) {
    sink_.write(callback_ != nullptr ? "})" : "}");
  } else {
    sink_.write("\r\n");
  }
  state_ = State::kDone;
}

void Reply::literal(const char* text, const char* json) {
  if (!open()) return;
  sink_.write(format_ == ReplyFormat::kJson ? json : text);
  close();
}

void Reply::integer(int64_t value) {
  char text[24];
  snprintf(text, sizeof text, "%" PRId64, value);
  literal(text, text);
}

void Reply::number(double value) {
  char text[kDoubleSize];
  format_double(text, value);
  literal(text, std::isfinite(value) ? text : "null");
}

void Reply::string(const char* text) {
  if (text == nullptr) {
    none();
    return;
  }
  if (state_ != State::kEmpty) return;
  begin_string();
  write(text);
  end_string();
}

void Reply::begin_string() {
  if (!open()) return;
  if (format_ == ReplyFormat::kJson) sink_.write("\"");
  state_ = State::kString;
}

void Reply::write(const char* data, size_t length) {
  if (state_ != State::kString) return;
  if (format_ == ReplyFormat::kJson) {
    escaper_.write(sink_, data, length);
  } else {
    sink_.write(data, length);
  }
}

void Reply::end_string() {
  if (state_ != State::kString) return;
  if (format_ == ReplyFormat::kJson) {
    escaper_.finish(sink_);
    sink_.write("\"");
  }
  close();
}

}  // namespace prometheus
