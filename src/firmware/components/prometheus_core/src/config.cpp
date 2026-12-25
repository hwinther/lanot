#include "prometheus/config.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>

#include "prometheus/node.hpp"

namespace prometheus {

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

char* trim(char* text) {
  while (is_space(*text)) ++text;
  size_t length = strlen(text);
  while (length > 0 && is_space(text[length - 1])) text[--length] = '\0';
  return text;
}

bool is_comment(const char* line) { return *line == '\0' || *line == '#' || *line == ';'; }

// "key = value"; false without an equals sign or a key.
bool split_option(char* line, char*& key, char*& value) {
  char* equals = strchr(line, '=');
  if (equals == nullptr) return false;
  *equals = '\0';
  key = trim(line);
  value = trim(equals + 1);
  return *key != '\0';
}

// "gpio5"
bool parse_raw_gpio(const char* name, int* gpio) {
  int32_t number = 0;
  if (strncmp(name, "gpio", 4) != 0 || name[4] < '0' || name[4] > '9' || !parse_int(name + 4, &number)) return false;
  if (number > INT8_MAX) return false;
  *gpio = static_cast<int>(number);
  return true;
}

lanot_err_t report(ConfigError& error, lanot_err_t code, const char* message) {
  error.message = message;
  return code;
}

}  // namespace

bool parse_int(const char* text, int32_t* value) {
  if (*text == '\0') return false;
  char* end = nullptr;
  errno = 0;
  const long number = strtol(text, &end, 10);
  if (end == text || errno != 0) return false;
  while (is_space(*end) || *end == '\n') ++end;
  if (*end != '\0') return false;
#if LONG_MAX > INT32_MAX
  if (number > INT32_MAX || number < INT32_MIN) return false;
#endif
  *value = static_cast<int32_t>(number);
  return true;
}

bool parse_bool(const char* text, bool* value) {
  static const char* const kTrue[] = {"true", "yes", "on", "1"};
  static const char* const kFalse[] = {"false", "no", "off", "0"};
  for (const char* word : kTrue) {
    if (strcmp(text, word) == 0) {
      *value = true;
      return true;
    }
  }
  for (const char* word : kFalse) {
    if (strcmp(text, word) == 0) {
      *value = false;
      return true;
    }
  }
  return false;
}

// --- BoardProfile ---

void BoardProfile::clear() {
  size_ = 0;
  name_[0] = '\0';
}

lanot_err_t BoardProfile::set_name(const char* name) {
  if (*name == '\0' || strlen(name) >= sizeof name_) return LANOT_ERR_INVALID_ARG;
  strcpy(name_, name);
  return LANOT_OK;
}

lanot_err_t BoardProfile::add(const char* name, int gpio) {
  int ignored = 0;
  const size_t length = strlen(name);
  if (length == 0 || length >= kMaxPinName || gpio < 0 || gpio > INT8_MAX || parse_raw_gpio(name, &ignored)) {
    return LANOT_ERR_INVALID_ARG;
  }
  for (const char* p = name; *p != '\0'; ++p) {
    const char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.')) {
      return LANOT_ERR_INVALID_ARG;
    }
  }
  if (find(name, &ignored) == LANOT_OK) return LANOT_ERR_INVALID_STATE;
  if (size_ == kMaxBoardPins) return LANOT_ERR_NO_MEM;
  strcpy(pins_[size_].name, name);
  pins_[size_].gpio = static_cast<int16_t>(gpio);
  ++size_;
  return LANOT_OK;
}

lanot_err_t BoardProfile::load(const char* board, const BoardPin* pins, size_t count) {
  clear();
  lanot_err_t result = set_name(board);
  for (size_t i = 0; i < count && result == LANOT_OK; ++i) result = add(pins[i].name, pins[i].gpio);
  if (result != LANOT_OK) clear();
  return result;
}

lanot_err_t BoardProfile::parse(const char* text, size_t length, ConfigError* error) {
  ConfigError local = {0, nullptr};
  ConfigError& problem = error != nullptr ? *error : local;
  problem = {0, nullptr};
  clear();
  if (memchr(text, '\0', length) != nullptr) return report(problem, LANOT_ERR_INVALID_ARG, "it is not a text file");

  lanot_err_t result = LANOT_OK;
  size_t position = 0;
  while (position < length && result == LANOT_OK) {
    ++problem.line;
    char buffer[96];
    size_t used = 0;
    bool too_long = false;
    for (; position < length && text[position] != '\n'; ++position) {
      if (used + 1 < sizeof buffer) {
        buffer[used++] = text[position];
      } else {
        too_long = true;
      }
    }
    ++position;
    buffer[used] = '\0';
    char* line = trim(buffer);
    if (is_comment(line)) continue;

    char* key = nullptr;
    char* value = nullptr;
    int32_t gpio = 0;
    if (too_long || !split_option(line, key, value)) {
      result = report(problem, LANOT_ERR_INVALID_ARG, "expected name = value");
    } else if (strcmp(key, "board") == 0) {
      result = set_name(value);
      if (result != LANOT_OK) problem.message = "bad board name";
    } else if (!parse_int(value, &gpio)) {
      result = report(problem, LANOT_ERR_INVALID_ARG, "the GPIO is not a number");
    } else {
      result = add(key, static_cast<int>(gpio));
      if (result != LANOT_OK) problem.message = "bad or repeated pin, or too many pins";
    }
  }
  if (result != LANOT_OK) {
    clear();
  } else {
    problem = {0, nullptr};
  }
  return result;
}

lanot_err_t BoardProfile::find(const char* logical, int* gpio) const {
  if (parse_raw_gpio(logical, gpio)) return LANOT_OK;
  for (size_t i = 0; i < size_; ++i) {
    if (strcmp(pins_[i].name, logical) == 0) {
      *gpio = pins_[i].gpio;
      return LANOT_OK;
    }
  }
  return LANOT_ERR_NOT_FOUND;
}

uint8_t BoardProfile::index(const char* logical) const {
  size_t i = 0;
  while (i < size_ && strcmp(pins_[i].name, logical) != 0) ++i;
  return i < size_ && i < UINT8_MAX ? static_cast<uint8_t>(i) : UINT8_MAX;
}

// --- DeviceConfig ---

void DeviceConfig::clear() {
  option_count_ = 0;
  header_options_ = 0;
  module_count_ = 0;
}

lanot_err_t DeviceConfig::parse(const char* text, size_t length, ConfigError* error) {
  ConfigError local = {0, nullptr};
  ConfigError& problem = error != nullptr ? *error : local;
  problem = {0, nullptr};
  clear();
  if (length > kMaxConfigText) return report(problem, LANOT_ERR_INVALID_SIZE, "the configuration is too long");
  if (memchr(text, '\0', length) != nullptr) return report(problem, LANOT_ERR_INVALID_ARG, "it is not a text file");

  // Keys and values stay where they are in storage_, with a zero written after each.
  memcpy(storage_, text, length);
  storage_[length] = '\0';
  lanot_err_t result = LANOT_OK;
  char* next = storage_;
  while (next != nullptr && result == LANOT_OK) {
    ++problem.line;
    char* line = next;
    next = strchr(line, '\n');
    if (next != nullptr) *next++ = '\0';
    line = trim(line);
    if (is_comment(line)) continue;
    result = *line == '[' ? parse_section(line, problem) : parse_option(line, problem);
  }
  if (result != LANOT_OK) {
    clear();
  } else {
    problem = {0, nullptr};
  }
  return result;
}

lanot_err_t DeviceConfig::parse_section(char* line, ConfigError& error) {
  const size_t length = strlen(line);
  if (line[length - 1] != ']') return report(error, LANOT_ERR_INVALID_ARG, "expected [Module name]");
  line[length - 1] = '\0';
  char* type = trim(line + 1);
  char* name = type;
  while (*name != '\0' && !is_space(*name)) ++name;
  if (*name != '\0') *name++ = '\0';
  name = trim(name);
  if (!valid_name(type, kMaxName) || !valid_name(name, kMaxName)) {
    return report(error, LANOT_ERR_INVALID_ARG, "expected [Module name]");
  }
  for (size_t i = 0; i < module_count_; ++i) {
    if (strcmp(module_name(i), name) == 0) return report(error, LANOT_ERR_INVALID_STATE, "the node name is taken");
  }
  if (module_count_ == kMaxNodes) return report(error, LANOT_ERR_NO_MEM, "too many modules");
  modules_[module_count_++] = {static_cast<uint16_t>(type - storage_), static_cast<uint16_t>(name - storage_),
                               static_cast<uint16_t>(option_count_), 0};
  return LANOT_OK;
}

lanot_err_t DeviceConfig::parse_option(char* line, ConfigError& error) {
  char* key = nullptr;
  char* value = nullptr;
  if (!split_option(line, key, value)) return report(error, LANOT_ERR_INVALID_ARG, "expected key = value");
  const bool header = module_count_ == 0;
  const char* existing = header ? get(key) : module_option(module_count_ - 1, key);
  if (existing != nullptr) return report(error, LANOT_ERR_INVALID_STATE, "the option is set twice");
  bool ignored = false;
  if (!header && strcmp(key, "prefix") == 0 && *value != '\0' && !valid_name(value, kMaxPrefix)) {
    return report(error, LANOT_ERR_INVALID_ARG, "bad prefix");
  }
  if (!header && strcmp(key, "enabled") == 0 && !parse_bool(value, &ignored)) {
    return report(error, LANOT_ERR_INVALID_ARG, "enabled is not true or false");
  }
  if (option_count_ == kMaxConfigOptions) return report(error, LANOT_ERR_NO_MEM, "too many options");
  options_[option_count_++] = {static_cast<uint16_t>(key - storage_), static_cast<uint16_t>(value - storage_)};
  if (header) {
    ++header_options_;
  } else {
    ++modules_[module_count_ - 1].option_count;
  }
  return LANOT_OK;
}

const char* DeviceConfig::find(size_t first, size_t count, const char* key) const {
  for (size_t i = first; i < first + count; ++i) {
    if (strcmp(storage_ + options_[i].key, key) == 0) return storage_ + options_[i].value;
  }
  return nullptr;
}

bool DeviceConfig::module_enabled(size_t index) const {
  const char* text = module_option(index, "enabled");
  bool enabled = true;
  if (text != nullptr) parse_bool(text, &enabled);
  return enabled;
}

}  // namespace prometheus
