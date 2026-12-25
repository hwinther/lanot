// The fake buses, with the time that the real ones take on the wire. Not the time that the driver and the CPU add.
#pragma once

#include <cstdint>
#include <numeric>

#include "fakes.hpp"

class TimedHal : public FakeHal {
 public:
  uint64_t elapsed_us = 0;

  void delay_ms(uint32_t milliseconds) override { spend(milliseconds * 1000ull); }
  uint32_t millis() override { return static_cast<uint32_t>(elapsed_us / 1000); }

  // Also called for the address at the start of every transfer.
  lanot_err_t i2c_probe(int bus, uint8_t address, uint32_t timeout_ms) override {
    spend(stuck ? timeout_ms * 1000ull : 90);
    return FakeHal::i2c_probe(bus, address, timeout_ms);
  }
  lanot_err_t i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                           size_t in_length, uint32_t timeout_ms) override {
    const lanot_err_t error = FakeHal::i2c_transfer(device, out, out_length, in, in_length, timeout_ms);
    // 9 bits for each byte, and the address again before a read
    if (error == LANOT_OK) spend((out_length + in_length + (in_length > 0 ? 1 : 0)) * 9 * 1000000ull / device.hz);
    return error;
  }

  lanot_err_t onewire_reset(int gpio, bool* present) override {
    spend(960);
    return FakeHal::onewire_reset(gpio, present);
  }
  lanot_err_t onewire_write_bit(int gpio, bool bit) override {
    spend(70);
    return FakeHal::onewire_write_bit(gpio, bit);
  }
  lanot_err_t onewire_read_bit(int gpio, bool* bit) override {
    spend(70);
    return FakeHal::onewire_read_bit(gpio, bit);
  }

  lanot_err_t pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) override {
    const lanot_err_t error = FakeHal::pulse_read(gpio, low_ms, lengths, capacity, count);
    const uint64_t measured = error == LANOT_OK ? std::accumulate(lengths, lengths + *count, uint64_t{500}) : 50000;
    spend(low_ms * 1000ull + measured);
    return error;
  }

 protected:
  virtual void spend(uint64_t microseconds) { elapsed_us += microseconds; }
};
