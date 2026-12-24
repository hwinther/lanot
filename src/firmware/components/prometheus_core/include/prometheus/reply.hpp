// The answer to one request, written to a sink in the format of the transport.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "prometheus/json.hpp"
#include "prometheus/sink.hpp"

struct lanot_reply {};

namespace prometheus {

enum class ReplyFormat {
  kText,  // UDP, TCP and serial: str(value) and \r\n
  kJson,  // HTTP: {"value": ...}, or callback({"value": ...})
};

// Only the first value counts; later ones are ignored.
class Reply : public lanot_reply {
 public:
  // `callback` is for JSON only and may be nullptr. It must outlive the reply.
  Reply(TextSink& sink, ReplyFormat format, const char* callback = nullptr)
      : sink_(sink), format_(format), callback_(callback) {}
  Reply(const Reply&) = delete;
  Reply& operator=(const Reply&) = delete;

  void none() { literal("None", "null"); }
  void boolean(bool value) { value ? literal("True", "true") : literal("False", "false"); }
  void integer(int64_t value);
  void number(double value);
  void string(const char* text);

  void begin_string();
  void write(const char* data, size_t length);
  void write(const char* text) { write(text, strlen(text)); }
  void end_string();

  bool sent() const { return state_ != State::kEmpty; }

  // For the dispatcher: drop what a command without a reply answers.
  void set_muted(bool muted) { muted_ = muted; }
  // For the dispatcher: end a string that was begun and not ended.
  void finish() { end_string(); }

 private:
  enum class State { kEmpty, kString, kDone };
  bool open();
  void close();
  void literal(const char* text, const char* json);

  TextSink& sink_;
  ReplyFormat format_;
  const char* callback_;
  JsonEscaper escaper_;
  State state_ = State::kEmpty;
  bool muted_ = false;
};

}  // namespace prometheus
