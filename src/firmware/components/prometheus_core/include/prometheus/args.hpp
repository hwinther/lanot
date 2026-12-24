// Command arguments: parse_args() in the Python version.
#pragma once

#include <cstddef>

#include "lanot/lanot_core.h"
#include "prometheus/limits.hpp"

struct lanot_args {};

namespace prometheus {

enum class ArgsFormat {
  kFrame,  // UDP, TCP and serial: taken as it is, as in the Python version
  kUrl,    // HTTP: names and values are percent-decoded, see url_decode.hpp
};

class Args : public lanot_args {
 public:
  Args() = default;
  Args(const Args&) = delete;
  Args& operator=(const Args&) = delete;

  // "key=value&flag". A repeated key keeps its position and takes the last value. Decoding comes after the
  // splitting, so an encoded & or = is data. Too long or too many arguments, or ones that cannot be decoded:
  // returns false and leaves it empty. kMaxFrame counts the text as it was sent.
  bool parse(const char* text, size_t length, ArgsFormat format = ArgsFormat::kFrame);

  size_t size() const { return size_; }
  const char* key(size_t index) const { return entries_[index].key; }
  // nullptr for a flag (True in Python).
  const char* value(size_t index) const { return entries_[index].value; }

  bool has(const char* key) const { return find(key) != nullptr; }
  // nullptr when the key is missing or a flag.
  const char* string(const char* key) const;
  bool is_flag(const char* key) const;

 private:
  struct Entry {
    const char* key;
    const char* value;
  };
  const Entry* find(const char* key) const;

  Entry entries_[kMaxArgs];
  size_t size_ = 0;
  char storage_[kMaxFrame + 1];
};

// The same rules as bytes.decode('utf-8') in Python: no overlong forms, no surrogates, nothing above U+10FFFF.
bool valid_utf8(const char* text, size_t length);

}  // namespace prometheus
