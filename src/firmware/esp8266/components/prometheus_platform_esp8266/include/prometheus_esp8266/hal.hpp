// The Hal interface of the core on ESP8266_RTOS_SDK: GPIO, ADC and time. The buses are not ported yet.
#pragma once

#include <cstdint>

#include "prometheus/platform.hpp"

namespace prometheus {

// The number of the ADC pin in board profiles. The chip has one, and it is not a GPIO.
constexpr int kEsp8266AdcPin = 17;

// Not thread safe by itself: the core calls it with the platform lock held.
class Esp8266Hal final : public Hal {
 public:
  Esp8266Hal() = default;
  Esp8266Hal(const Esp8266Hal&) = delete;
  Esp8266Hal& operator=(const Esp8266Hal&) = delete;

  lanot_err_t gpio_mode(int gpio, lanot_gpio_mode_t mode) override;
  lanot_err_t gpio_write(int gpio, bool level) override;
  lanot_err_t gpio_read(int gpio, bool* level) override;
  // 0 to 4095 as on every chip, scaled up from the 10 bits that this one measures. So the value moves in steps of about 4,
  // and full scale is 1 V on the pin of the chip. The MicroPython version answers 0 to 1024 here.
  lanot_err_t adc_read(int gpio, int32_t* value) override;

  void delay_ms(uint32_t milliseconds) override;
  uint32_t millis() override;

  // LANOT_ERR_NOT_SUPPORTED from here on
  lanot_err_t i2c_open(int bus, int sda, int scl) override;
  lanot_err_t i2c_probe(int bus, uint8_t address, uint32_t timeout_ms) override;
  lanot_err_t i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                           size_t in_length, uint32_t timeout_ms) override;
  lanot_err_t onewire_open(int gpio) override;
  lanot_err_t onewire_reset(int gpio, bool* present) override;
  lanot_err_t onewire_write_bit(int gpio, bool bit) override;
  lanot_err_t onewire_read_bit(int gpio, bool* bit) override;
  lanot_err_t pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) override;
  lanot_err_t pixels_write(int gpio, const uint8_t* data, size_t length) override;

 private:
  bool adc_ready_ = false;
};

}  // namespace prometheus
