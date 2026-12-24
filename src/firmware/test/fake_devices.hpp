// Devices for the fake buses, written from the datasheets. Nothing here was recorded from real hardware.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include "fakes.hpp"

using Bytes = std::vector<uint8_t>;

// Registers of one byte each, with a pointer that moves on by itself: DS1307, BMP280.
class ByteRegisters : public FakeI2cDevice {
 public:
  std::array<uint8_t, 256> memory{};
  uint8_t pointer = 0;

  void set(uint8_t reg, const Bytes& data) { std::copy(data.begin(), data.end(), memory.begin() + reg); }
  bool write(const Bytes& data) override {
    pointer = data[0];
    for (size_t i = 1; i < data.size(); ++i) memory[pointer++] = data[i];
    return true;
  }
  bool read(size_t length, Bytes& data) override {
    while (data.size() < length) data.push_back(memory[pointer++]);
    return true;
  }
};

// Registers of any length, where reading past the end of one goes on with the next: ADS1115, HDC1080, CCS811.
class WideRegisters : public FakeI2cDevice {
 public:
  std::map<uint8_t, Bytes> registers;
  uint8_t pointer = 0;

  bool write(const Bytes& data) override {
    pointer = data[0];
    if (data.size() > 1) registers[pointer] = Bytes(data.begin() + 1, data.end());
    return true;
  }
  bool read(size_t length, Bytes& data) override {
    for (auto it = registers.find(pointer); it != registers.end() && data.size() < length; ++it) {
      data.insert(data.end(), it->second.begin(), it->second.end());
    }
    data.resize(std::min(data.size(), length));
    return true;
  }
};

// Any number of 1-Wire thermometers on one line, down to the bits: the search in Maxim application note 187, and the
// commands of DS18S20 and DS18B20.
class FakeThermometers : public FakeOneWire {
 public:
  struct Device {
    std::array<uint8_t, 8> rom;
    std::array<uint8_t, 9> scratchpad;
  };
  std::vector<Device> devices;
  int conversions = 0;

  // Completes both checksums. The seven bytes start with the family code; the eight with the temperature.
  void add(const Bytes& rom, const Bytes& scratchpad) {
    Device device = {};
    std::copy(rom.begin(), rom.end(), device.rom.begin());
    device.rom[7] = lanot_onewire_crc8(device.rom.data(), 7);
    std::copy(scratchpad.begin(), scratchpad.end(), device.scratchpad.begin());
    device.scratchpad[8] = lanot_onewire_crc8(device.scratchpad.data(), 8);
    devices.push_back(device);
  }

  bool reset() override {
    state_ = State::kRomCommand;
    bit_ = 0;
    byte_ = 0;
    active_.assign(devices.size(), true);
    return !devices.empty();
  }
  void write_bit(bool bit) override {
    if (state_ == State::kSearch) {
      for (size_t i = 0; i < devices.size(); ++i) {
        if (rom_bit(i) != bit) active_[i] = false;
      }
      phase_ = 0;
      if (++bit_ == 64) state_ = State::kIdle;
      return;
    }
    if (state_ == State::kMatch) {
      for (size_t i = 0; i < devices.size(); ++i) {
        if (rom_bit(i) != bit) active_[i] = false;
      }
      if (++bit_ == 64) next(State::kFunction);
      return;
    }
    byte_ = static_cast<uint8_t>(byte_ | (bit ? 1u << bit_ : 0));
    if (++bit_ < 8) return;
    const uint8_t command = byte_;
    if (state_ == State::kRomCommand) {
      next(command == 0xf0 ? State::kSearch : command == 0x55 ? State::kMatch : command == 0xcc ? State::kFunction
                                                                                                : State::kIdle);
    } else if (state_ == State::kFunction) {
      if (command == 0x44) ++conversions;
      next(command == 0xbe ? State::kScratchpad : State::kIdle);
    }
  }
  bool read_bit() override {
    // the line is low when any device pulls it low
    bool level = true;
    if (state_ == State::kSearch) {
      for (size_t i = 0; i < devices.size(); ++i) {
        if (active_[i] && rom_bit(i) == (phase_ == 1)) level = false;
      }
      ++phase_;
    } else if (state_ == State::kScratchpad && bit_ < 72) {
      for (size_t i = 0; i < devices.size(); ++i) {
        if (active_[i] && (devices[i].scratchpad[bit_ / 8] >> (bit_ % 8) & 1) == 0) level = false;
      }
      ++bit_;
    }
    return level;
  }

 private:
  enum class State { kIdle, kRomCommand, kSearch, kMatch, kFunction, kScratchpad };
  void next(State state) {
    state_ = state;
    bit_ = 0;
    byte_ = 0;
    phase_ = 0;
  }
  bool rom_bit(size_t device) const { return (devices[device].rom[bit_ / 8] >> (bit_ % 8) & 1) != 0; }

  State state_ = State::kIdle;
  size_t bit_ = 0;
  uint8_t byte_ = 0;
  int phase_ = 0;
  std::vector<bool> active_;
};

// What a DHT11 or DHT22 answers with these five bytes, in microseconds: released, 80 low, 80 high, then for each bit 50
// low and 26 or 70 high, and 50 low at the end.
inline std::vector<uint16_t> dht_pulses(const Bytes& data) {
  std::vector<uint16_t> lengths = {30, 80, 80};
  for (const uint8_t byte : data) {
    for (int bit = 7; bit >= 0; --bit) {
      lengths.push_back(50);
      lengths.push_back((byte >> bit & 1) != 0 ? 70 : 26);
    }
  }
  lengths.push_back(50);
  return lengths;
}

// Every channel measures something else.
class FakeAds1115 : public WideRegisters {
 public:
  std::array<uint16_t, 4> channels{};
  std::vector<uint16_t> configs;

  bool write(const Bytes& data) override {
    WideRegisters::write(data);
    if (data[0] == 1 && data.size() == 3) {
      configs.push_back(static_cast<uint16_t>(data[1] << 8 | data[2]));
      const uint16_t value = channels[data[1] >> 4 & 3];
      registers[0] = {static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    }
    return true;
  }
};

// Remembers what it was told, and reads give one prepared answer each. The Nano, and displays that are only written to.
class FakeTalker : public FakeI2cDevice {
 public:
  std::vector<Bytes> written;
  std::vector<Bytes> answers;

  bool write(const Bytes& data) override {
    written.push_back(data);
    return true;
  }
  bool read(size_t, Bytes& data) override {
    if (answers.empty()) return true;
    data = answers.front();
    answers.erase(answers.begin());
    return true;
  }
};

// Everything that nodetest looks for, in the state it has after power on. The DHT11 and the thermometers are on every
// pin, so that it does not matter where the board profile has them.
struct Breadboard {
  FakeTalker ssd1306;
  ByteRegisters ds1307;
  WideRegisters ccs811;
  FakeAds1115 ads1115;
  FakeTalker nano;
  ByteRegisters bmp280;
  WideRegisters hdc1080;
  FakeThermometers thermometers;

  explicit Breadboard(FakeHal& hal) {
    hal.i2c[{0, 0x3c}] = &ssd1306;
    hal.i2c[{0, 0x68}] = &ds1307;
    hal.i2c[{0, 0x5a}] = &ccs811;
    hal.i2c[{0, 0x48}] = &ads1115;
    hal.i2c[{0, 0x08}] = &nano;
    hal.i2c[{0, 0x76}] = &bmp280;
    hal.i2c[{0, 0x40}] = &hdc1080;
    ccs811.registers = {{0x00, {0x10}}, {0x20, {0x81}}};
    bmp280.set(0xd0, {0x58});
    // The example in chapter 3.12 of the BMP280 datasheet: 25.08 degrees and 100656 Pa with the 32-bit formulas
    const int calibration[] = {27504, 26435, -1000, 36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000};
    for (int i = 0; i < 12; ++i) {
      bmp280.set(static_cast<uint8_t>(0x88 + 2 * i),
                 {static_cast<uint8_t>(calibration[i] & 0xff), static_cast<uint8_t>(calibration[i] >> 8 & 0xff)});
    }
    bmp280.set(0xf7, {0x65, 0x5a, 0xc0, 0x7e, 0xed, 0x00});
    hdc1080.registers = {{0x00, {0x64, 0x00}}, {0x01, {0x80, 0x00}}, {0xff, {0x10, 0x50}}};
    thermometers.add({0x28, 0xff, 0x64, 0x1e, 0x0f, 0x2a, 0x03}, {0x91, 0x01, 0xff, 0xff, 0x7f, 0xff, 0x0c, 0x10});
    for (int gpio = 0; gpio < 64; ++gpio) {
      hal.onewire[gpio] = &thermometers;
      hal.pulses[gpio] = dht_pulses({0, 0, 0, 0, 0});
    }
  }
};
