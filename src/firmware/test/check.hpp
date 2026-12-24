// The whole test framework: checks that count, print and carry on.
#pragma once

#include <cstdio>
#include <string>

namespace check {

inline int passed = 0;
inline int failed = 0;

inline void that(bool ok, const char* file, int line, const std::string& message) {
  if (ok) {
    ++passed;
    return;
  }
  ++failed;
  printf("%s:%d: FAILED: %s\n", file, line, message.c_str());
}

template <typename T>
std::string text(const T& value) {
  return std::to_string(value);
}
inline std::string text(const std::string& value) { return "\"" + value + "\""; }
inline std::string text(const char* value) { return value != nullptr ? "\"" + std::string(value) + "\"" : "NULL"; }

inline int report() {
  printf("%d checks passed, %d failed\n", passed, failed);
  return failed == 0 && passed > 0 ? 0 : 1;
}

}  // namespace check

#define CHECK(condition) check::that((condition), __FILE__, __LINE__, #condition)
#define CHECK_EQ(actual, expected)                                                                   \
  do {                                                                                               \
    const auto check_a = (actual);                                                                   \
    const decltype(check_a) check_e = (expected);                                                    \
    check::that(check_a == check_e, __FILE__, __LINE__,                                              \
                std::string(#actual) + " is " + check::text(check_a) + ", not " + check::text(check_e)); \
  } while (false)
#define CHECK_STR(actual, expected)                                                                   \
  do {                                                                                                \
    const std::string check_a = (actual);                                                             \
    const std::string check_e = (expected);                                                           \
    check::that(check_a == check_e, __FILE__, __LINE__,                                               \
                std::string(#actual) + "\n    is  " + check::text(check_a) + "\n    not " + check::text(check_e)); \
  } while (false)
