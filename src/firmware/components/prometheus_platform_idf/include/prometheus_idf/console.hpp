// Commands from the default console of the chip: a serial port, or the built-in USB port.
#pragma once

#include <cstddef>

#include "esp_err.h"
#include "prometheus/dispatcher.hpp"
#include "prometheus/frame.hpp"
#include "prometheus/limits.hpp"
#include "prometheus/sink.hpp"

namespace prometheus {

// Turns each line into a frame and runs it like a server does. The README tells how a line is written. The object is a
// few kilobytes; make it static.
class SerialConsole {
 public:
  explicit SerialConsole(Dispatcher& dispatcher) : dispatcher_(dispatcher) {}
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
  bool is_tree_command(const char* word, size_t length);

  Dispatcher& dispatcher_;
  FrameParser parser_;
  char line_[kMaxFrame + 1];  // room for \r and \n after the longest command the parser takes
  size_t length_ = 0;
  bool too_long_ = false;
  char last_ = '\0';
  char reply_[2048];  // `cap` is the longest answer: at most kMaxCommands * kMaxKey
};

}  // namespace prometheus
