// A platform, pins and a string sink for the tests.
#pragma once

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <utility>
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

// A device on a fake I2C bus. False is a missing acknowledge.
class FakeI2cDevice {
 public:
  virtual ~FakeI2cDevice() = default;
  virtual bool write(const std::vector<uint8_t>& data) = 0;
  virtual bool read(size_t length, std::vector<uint8_t>& data) = 0;
};

// The devices on a fake 1-Wire line.
class FakeOneWire {
 public:
  virtual ~FakeOneWire() = default;
  virtual bool reset() = 0;  // true when there is a device
  virtual void write_bit(bool bit) = 0;
  virtual bool read_bit() = 0;
};

class FakeHal : public prometheus::Hal {
 public:
  std::map<int, bool> levels;
  std::map<int, int32_t> analog;
  std::map<int, lanot_gpio_mode_t> modes;
  bool broken = false;

  // --- Buses. What is connected comes from the tests, see fake_devices.hpp. ---
  std::map<std::pair<int, int>, FakeI2cDevice*> i2c;  // bus and address
  std::map<int, FakeOneWire*> onewire;                // by GPIO
  std::map<int, std::vector<uint16_t>> pulses;        // what comes after the start pulse; nothing when it is missing
  std::map<int, std::vector<uint8_t>> pixels;
  std::vector<std::vector<uint8_t>> pixels_written;   // all of them, from any pin
  std::function<void(int, bool)> on_write;            // sees every level written to a pin
  bool stuck = false;  // all buses held low
  std::map<int, std::pair<int, int>> i2c_pins;
  uint32_t clock_ms = 0;
  uint32_t last_timeout_ms = 0;
  uint32_t last_hz = 0;
  uint32_t last_low_ms = 0;

  void delay_ms(uint32_t milliseconds) override { clock_ms += milliseconds; }
  uint32_t millis() override { return clock_ms; }

  lanot_err_t i2c_open(int bus, int sda, int scl) override {
    const auto entry = i2c_pins.insert({bus, {sda, scl}}).first;
    return entry->second == std::make_pair(sda, scl) ? LANOT_OK : LANOT_ERR_INVALID_STATE;
  }
  lanot_err_t i2c_probe(int bus, uint8_t address, uint32_t) override {
    if (i2c_pins.count(bus) == 0) return LANOT_ERR_INVALID_STATE;
    if (stuck) return LANOT_ERR_TIMEOUT;
    return i2c.count({bus, address}) != 0 ? LANOT_OK : LANOT_ERR_NO_RESPONSE;
  }
  lanot_err_t i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                           size_t in_length, uint32_t timeout_ms) override {
    last_timeout_ms = timeout_ms;
    last_hz = device.hz;
    const lanot_err_t error = i2c_probe(device.bus, device.address, timeout_ms);
    if (error != LANOT_OK) return error;
    FakeI2cDevice& fake = *i2c[{device.bus, device.address}];
    if (out_length > 0 && !fake.write(std::vector<uint8_t>(out, out + out_length))) return LANOT_ERR_NO_RESPONSE;
    if (in_length == 0) return LANOT_OK;
    std::vector<uint8_t> data;
    if (!fake.read(in_length, data)) return LANOT_ERR_NO_RESPONSE;
    data.resize(in_length, 0xff);  // nobody drives the bus
    std::copy(data.begin(), data.end(), in);
    return LANOT_OK;
  }

  lanot_err_t onewire_open(int) override { return result(); }
  lanot_err_t onewire_reset(int gpio, bool* present) override {
    if (stuck) return LANOT_ERR_TIMEOUT;
    *present = onewire.count(gpio) != 0 && onewire[gpio]->reset();
    return LANOT_OK;
  }
  lanot_err_t onewire_write_bit(int gpio, bool bit) override {
    if (onewire.count(gpio) != 0) onewire[gpio]->write_bit(bit);
    return LANOT_OK;
  }
  lanot_err_t onewire_read_bit(int gpio, bool* bit) override {
    *bit = onewire.count(gpio) == 0 || onewire[gpio]->read_bit();
    return LANOT_OK;
  }

  lanot_err_t pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) override {
    last_low_ms = low_ms;
    if (stuck) return LANOT_ERR_TIMEOUT;
    const std::vector<uint16_t>& all = pulses[gpio];
    *count = std::min(capacity, all.size());
    std::copy(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(*count), lengths);
    return LANOT_OK;
  }
  lanot_err_t pixels_write(int gpio, const uint8_t* data, size_t length) override {
    pixels[gpio].assign(data, data + length);
    pixels_written.push_back(pixels[gpio]);
    return result();
  }

  lanot_err_t gpio_mode(int gpio, lanot_gpio_mode_t mode) override {
    modes[gpio] = mode;
    return result();
  }
  lanot_err_t gpio_write(int gpio, bool level) override {
    if (!broken) {
      levels[gpio] = level;
      if (on_write) on_write(gpio, level);
    }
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
  const prometheus::BoardPin pins[] = {{"i2c0.sda", 21}, {"i2c0.scl", 22}, {"i2c1.sda", 32}, {"i2c1.scl", 33}};
  board.load("test", pins, 4);
  const prometheus::ModuleConfig module_config(config, 0, board);
  const lanot_module_t* found = prometheus::find_module(module.c_str());
  return found != nullptr ? found->probe(&module_config, &parent) : LANOT_ERR_NOT_FOUND;
}

// One UDP datagram through parser and dispatcher; returns everything that is sent back.
// Keeps what was saved, and can fail like a chip that loses its power.
class FakeAuthStore : public prometheus::AuthStore {
 public:
  prometheus::AuthRecord record = {};
  int writes = 0;
  bool readable = true;
  bool writable = true;

  bool load(prometheus::AuthRecord* out) override {
    *out = record;
    return readable;
  }
  bool save_key(const uint8_t* key) override {
    if (!writable) return false;
    ++writes;
    record.has_key = key != nullptr;
    if (key != nullptr) memcpy(record.key, key, sizeof record.key);
    return true;
  }
  bool save_counter(uint32_t counter) override {
    if (!writable) return false;
    ++writes;
    record.counter = counter;
    return true;
  }
};

// 000102...1f, which nobody should use for a device.
constexpr char kTestKey[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";

// The same for the name of the device.
class FakeNameStore : public prometheus::NameStore {
 public:
  std::string stored;
  int writes = 0;
  bool writable = true;

  void load(char (&name)[prometheus::kMaxDeviceName + 1]) override { snprintf(name, sizeof name, "%s", stored.c_str()); }
  bool save(const char* name) override {
    if (!writable) return false;
    ++writes;
    stored = name;
    return true;
  }
};

// For tests of what commands do: anyone may run them, as before there were signatures.
inline void open_commands(prometheus::Dispatcher& dispatcher) {
  static FakeAuthStore store;
  dispatcher.auth().begin(store, "a0b1c2d3e4f5", true);
}

inline std::string send_datagram(prometheus::Dispatcher& dispatcher, prometheus::FrameParser& parser,
                                 const std::string& datagram,
                                 prometheus::Origin origin = prometheus::Origin::kNetwork) {
  StringSink sink;
  const auto handle = [&](const prometheus::Frame& frame) {
    prometheus::Args args;
    if (!args.parse(frame.args, frame.args_length)) return;
    prometheus::Reply reply(sink, prometheus::ReplyFormat::kText);
    dispatcher.handle(frame.command, frame.command_length, args, reply, origin);
  };
  const char* data = datagram.data();
  size_t length = datagram.size();
  prometheus::Frame frame;
  while (parser.next(data, length, frame)) handle(frame);
  return sink.text;
}
