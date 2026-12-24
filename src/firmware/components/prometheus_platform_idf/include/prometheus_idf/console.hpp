// Commands from the default console of the chip: a serial port, or the built-in USB port.
#pragma once

#include <cstddef>

#include "esp_err.h"
#include "prometheus/dispatcher.hpp"
#include "prometheus/frame.hpp"
#include "prometheus/limits.hpp"
#include "prometheus/sink.hpp"

// The longest answer the console can show. `cap` needs up to kMaxCommands * kMaxKey.
#ifndef LANOT_CONSOLE_REPLY
#define LANOT_CONSOLE_REPLY 2048
#endif

namespace prometheus {

// What a console can do that the network cannot. Both are optional.
struct ConsoleHooks {
  // Runs a command that only exists on the console, before the dispatcher sees the line. It is called without the core
  // lock. False, without an answer, when the line is something else.
  bool (*run)(const char* line, lanot_reply_t* reply) = nullptr;
  // Whether the next character after `line` is part of a password. It is then shown as a star.
  bool (*hides_input)(const char* line, size_t length) = nullptr;
};

// Turns each line into a frame and runs it like a server does. The README tells how a line is written. The object is a
// few kilobytes; make it static.
class SerialConsole {
 public:
  explicit SerialConsole(Dispatcher& dispatcher, const ConsoleHooks& hooks = ConsoleHooks())
      : dispatcher_(dispatcher), hooks_(hooks) {}
  SerialConsole(const SerialConsole&) = delete;
  SerialConsole& operator=(const SerialConsole&) = delete;

  // Installs the driver of the console and starts a task that reads from it. Call it once.
  esp_err_t start();

 private:
  static void task(void* self);
  void run();
  void input(char c);
  void run_line();
  void run_frame(const Frame& frame);
  void print_reply(const BufferSink& sink);
  bool is_tree_command(const char* word, size_t length);

  Dispatcher& dispatcher_;
  const ConsoleHooks hooks_;
  FrameParser parser_;
  char line_[kMaxFrame + 1];  // room for \r and \n after the longest command the parser takes
  size_t length_ = 0;
  bool too_long_ = false;
  char last_ = '\0';
  char reply_[LANOT_CONSOLE_REPLY];
  static_assert(sizeof(reply_) >= kMaxCommands * kMaxKey, "LANOT_CONSOLE_REPLY is too small for the answer to cap");
};

}  // namespace prometheus
