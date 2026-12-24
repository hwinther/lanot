// A platform, pins and a string sink for the tests.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "prometheus/config.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/frame.hpp"
#include "prometheus/json_api.hpp"
#include "prometheus/modules.hpp"
#include "prometheus/platform.hpp"

class StringSink : public prometheus::TextSink {
 public:
  using TextSink::write;
  void write(const char* data, size_t length) override { text.append(data, length); }
  std::string text;
};

class FakePlatform : public prometheus::Platform {
 public:
  // The same values as patch_platform() in dump_golden.py. "MicroPython" only to match the golden files.
  prometheus::SystemInfo system = {"esp32", "1.2.0", "v1.2-3-gabc", "Test board", "MicroPython", "1.2.3", "4.5.6"};
  bool has_free_space = true;
  int resets = 0;
  int stops = 0;
  int locked = 0;
  int locks = 0;
  std::vector<std::string> logged;

  const prometheus::SystemInfo& info() override { return system; }
  uint64_t uptime_seconds() override { return 4242; }
  bool free_space(uint64_t* filesystem, uint64_t* memory) override {
    *filesystem = 4096 * 333;
    *memory = 98765;
    return has_free_space;
  }
  void request_reset() override { ++resets; }
  void request_stop() override { ++stops; }
  void log(lanot_log_level_t, const char* message) override { logged.push_back(message); }
  void lock() override {
    ++locked;
    ++locks;
  }
  void unlock() override { --locked; }
};

class FakeHal : public prometheus::Hal {
 public:
  std::map<int, bool> levels;
  std::map<int, int32_t> analog;
  std::map<int, lanot_gpio_mode_t> modes;
  bool broken = false;

  lanot_err_t gpio_mode(int gpio, lanot_gpio_mode_t mode) override {
    modes[gpio] = mode;
    return result();
  }
  lanot_err_t gpio_write(int gpio, bool level) override {
    if (!broken) levels[gpio] = level;
    return result();
  }
  lanot_err_t gpio_read(int gpio, bool* level) override {
    *level = levels[gpio];
    return result();
  }
  lanot_err_t adc_read(int gpio, int32_t* value) override {
    *value = analog[gpio];
    return result();
  }

 private:
  lanot_err_t result() const { return broken ? LANOT_FAIL : LANOT_OK; }
};

// Starts one instance of a registered module below any node.
inline lanot_err_t start_module(prometheus::Node& parent, const std::string& module, const std::string& name,
                                const std::string& options) {
  const std::string text = "[" + module + " " + name + "]\n" + options;
  prometheus::DeviceConfig config;
  const lanot_err_t error = config.parse(text.data(), text.size(), nullptr);
  if (error != LANOT_OK) return error;
  prometheus::BoardProfile board;
  const prometheus::ModuleConfig module_config(config, 0, board);
  const lanot_module_t* found = prometheus::find_module(module.c_str());
  return found != nullptr ? found->probe(&module_config, &parent) : LANOT_ERR_NOT_FOUND;
}

// One UDP datagram through parser and dispatcher; returns everything that is sent back.
inline std::string send_datagram(prometheus::Dispatcher& dispatcher, prometheus::FrameParser& parser,
                                 const std::string& datagram) {
  StringSink sink;
  const auto handle = [&](const prometheus::Frame& frame) {
    prometheus::Args args;
    if (!args.parse(frame.args, frame.args_length)) return;
    prometheus::Reply reply(sink, prometheus::ReplyFormat::kText);
    dispatcher.handle(frame.command, frame.command_length, args, reply);
  };
  const char* data = datagram.data();
  size_t length = datagram.size();
  prometheus::Frame frame;
  while (parser.next(data, length, frame)) handle(frame);
  return sink.text;
}
