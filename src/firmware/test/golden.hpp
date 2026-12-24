// The format of the golden files, see dump_golden.py.
#pragma once

#include <cstdlib>
#include <string>

#include "fakes.hpp"

inline std::string escape(const std::string& data) {
  std::string out;
  for (const char c : data) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (c == '\\') {
      out += "\\\\";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\n') {
      out += "\\n";
    } else if (byte >= 0x20 && byte < 0x7f) {
      out += c;
    } else {
      char text[8];
      snprintf(text, sizeof text, "\\x%02x", byte);
      out += text;
    }
  }
  return out;
}

inline std::string unescape(const std::string& text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '\\') {
      out += text[i];
      continue;
    }
    const char kind = text.at(++i);
    if (kind == 'x') {
      out += static_cast<char>(strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else {
      out += kind == 'r' ? '\r' : kind == 'n' ? '\n' : kind;
    }
  }
  return out;
}

inline std::string trim_end(std::string text) {
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

inline std::string run_http(prometheus::JsonApi& api, const std::string& target) {
  StringSink sink;
  const prometheus::HttpStatus status = api.handle(target.data(), target.size(), sink);
  return std::to_string(static_cast<int>(status)) + " " + sink.text;
}
