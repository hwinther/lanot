// Device configuration and board profiles. Only the data model and the text format; reading the text
// from NVS or a file is up to the platform.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"
#include "prometheus/limits.hpp"

struct lanot_config {};

namespace prometheus {

struct ConfigError {
  size_t line;  // counted from 1
  const char* message;
};

struct BoardPin {
  const char* name;
  int gpio;
};

// Maps logical pin names (led0, adc0, ow0, i2c0.sda) to GPIO numbers. As text:
//
//   board = nodemcu-32s
//   led0 = 2
//   i2c0.sda = 21
class BoardProfile {
 public:
  void clear();
  lanot_err_t add(const char* name, int gpio);
  lanot_err_t load(const char* board, const BoardPin* pins, size_t count);
  // On an error the profile is left empty.
  lanot_err_t parse(const char* text, size_t length, ConfigError* error);

  const char* name() const { return name_; }
  size_t size() const { return size_; }
  // "gpio5" is GPIO 5 on every board.
  lanot_err_t find(const char* logical, int* gpio) const;
  // A number for a logical name, the same for all names like "gpio5", and the name for a number.
  uint8_t index(const char* logical) const;
  const char* name_at(uint8_t index) const { return index < size_ ? pins_[index].name : "a GPIO number"; }

 private:
  lanot_err_t set_name(const char* name);

  struct Pin {
    char name[kMaxPinName];
    int16_t gpio;
  };
  Pin pins_[kMaxBoardPins];
  size_t size_ = 0;
  char name_[kMaxName] = {};
};

// Which modules a device runs, and with which options:
//
//   # comment
//   device = nodetest
//   board = nodemcu-32s
//
//   [Led blue_led]
//   prefix = b
//   pin = led0
//   inverted = true
//
// A section is `[<module> <node name>]`. All modules know `prefix` and `enabled`; the other options
// belong to the module. Lines starting with # or ; are comments.
class DeviceConfig {
 public:
  void clear();
  // On an error the configuration is left empty.
  lanot_err_t parse(const char* text, size_t length, ConfigError* error);

  // Options before the first section; nullptr when not set.
  const char* get(const char* key) const { return find(0, header_options_, key); }

  size_t module_count() const { return module_count_; }
  const char* module_type(size_t index) const { return storage_ + modules_[index].type; }
  const char* module_name(size_t index) const { return storage_ + modules_[index].name; }
  const char* module_option(size_t index, const char* key) const {
    return find(modules_[index].first_option, modules_[index].option_count, key);
  }
  bool module_enabled(size_t index) const;

 private:
  struct Option {
    uint16_t key;
    uint16_t value;
  };
  struct Module {
    uint16_t type;
    uint16_t name;
    uint16_t first_option;
    uint16_t option_count;
  };
  const char* find(size_t first, size_t count, const char* key) const;
  lanot_err_t parse_section(char* line, ConfigError& error);
  lanot_err_t parse_option(char* line, ConfigError& error);

  char storage_[kMaxConfigText + 1];
  Option options_[kMaxConfigOptions];
  Module modules_[kMaxNodes];
  size_t option_count_ = 0;
  size_t header_options_ = 0;
  size_t module_count_ = 0;
};

// What a module sees of the configuration; becomes a lanot_config_t.
class ModuleConfig : public lanot_config {
 public:
  ModuleConfig(const DeviceConfig& device, size_t index, const BoardProfile& board)
      : device_(device), index_(index), board_(board) {}

  const char* name() const { return device_.module_name(index_); }
  const char* option(const char* key) const { return device_.module_option(index_, key); }
  const BoardProfile& board() const { return board_; }

 private:
  const DeviceConfig& device_;
  size_t index_;
  const BoardProfile& board_;
};

// true/false, yes/no, on/off, 1/0.
bool parse_bool(const char* text, bool* value);
bool parse_int(const char* text, int32_t* value);

}  // namespace prometheus
