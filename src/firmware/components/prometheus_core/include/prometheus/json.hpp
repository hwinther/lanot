// JSON output with the same bytes as json.dumps() in Python.
#pragma once

#include <cstddef>
#include <cstdint>

#include "prometheus/sink.hpp"

namespace prometheus {

// The contents of a JSON string, fed in pieces of UTF-8. Non-ASCII becomes \uXXXX; invalid UTF-8 becomes
// \ufffd, where Python raises.
class JsonEscaper {
 public:
  void write(TextSink& sink, const char* data, size_t length);
  // Ends the string; a cut-off UTF-8 sequence is replaced too.
  void finish(TextSink& sink);

 private:
  void put(TextSink& sink, uint32_t code);

  uint32_t code_ = 0;
  uint32_t minimum_ = 0;
  uint8_t pending_ = 0;
};

// Writes the text in quotes.
void write_json_string(TextSink& sink, const char* text);

constexpr size_t kDoubleSize = 32;
// repr() of a Python float: the fewest digits that give the same value back.
void format_double(char (&buffer)[kDoubleSize], double value);

}  // namespace prometheus
