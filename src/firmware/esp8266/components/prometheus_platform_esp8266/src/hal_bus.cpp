// I2C, 1-Wire, pulses and pixels on ESP8266_RTOS_SDK. What happens on the pins is in bit_bang.hpp. Not tried on hardware.
#include "bit_bang.hpp"
#include "driver/gpio.h"
#include "driver/soc.h"
#include "esp8266/gpio_struct.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus_esp8266/hal.hpp"
#include "rom/ets_sys.h"
#include "sdkconfig.h"

namespace prometheus {

namespace {

constexpr uint32_t kProbeHz = 100000;  // slow, for a bus with weak pull-ups

struct CycleCounter {
  static constexpr uint32_t kCyclesPerUs = CONFIG_ESP8266_DEFAULT_CPU_FREQ_MHZ;
  LANOT_INLINE uint32_t cycles() const { return soc_get_ccount(); }
};

// Not gpio_set_level(): it checks the pin again each time, and it is in flash.
LANOT_INLINE void write_pins(uint32_t mask, bool level) {
  if (level) {
    GPIO.out_w1ts = mask;
  } else {
    GPIO.out_w1tc = mask;
  }
}
LANOT_INLINE bool read_pins(uint32_t mask) { return (GPIO.in & mask) != 0; }

class I2cPins : public CycleCounter {
 public:
  I2cPins(int sda, int scl) : sda_(1u << sda), scl_(1u << scl) {}
  void sda(bool level) { write_pins(sda_, level); }
  void scl(bool level) { write_pins(scl_, level); }
  bool sda() const { return read_pins(sda_); }
  bool scl() const { return read_pins(scl_); }

 private:
  const uint32_t sda_;
  const uint32_t scl_;
};

class Line : public CycleCounter {
 public:
  LANOT_INLINE explicit Line(int gpio) : mask_(1u << gpio) {}
  LANOT_INLINE void low() { write_pins(mask_, false); }
  LANOT_INLINE void high() { write_pins(mask_, true); }
  LANOT_INLINE bool read() const { return read_pins(mask_); }
  // portENTER_CRITICAL() would not do: the interrupt of the WiFi hardware is one that it does not keep out
  LANOT_INLINE void lock() { vPortETSIntrLock(); }
  LANOT_INLINE void unlock() { vPortETSIntrUnlock(); }

 private:
  const uint32_t mask_;
};

// In RAM, because the first use of code in flash can take tens of microseconds.
IRAM_ATTR __attribute__((noinline)) bool reset_line(int gpio) {
  Line line(gpio);
  return onewire_presence(line);
}
IRAM_ATTR __attribute__((noinline)) void write_line(int gpio, bool bit) {
  Line line(gpio);
  onewire_write(line, bit);
}
IRAM_ATTR __attribute__((noinline)) bool read_line(int gpio) {
  Line line(gpio);
  return onewire_read(line);
}
IRAM_ATTR __attribute__((noinline)) lanot_err_t read_line_pulses(int gpio, uint16_t* lengths, size_t capacity,
                                                                 size_t* count) {
  Line line(gpio);
  return read_pulses(line, lengths, capacity, count);
}
IRAM_ATTR __attribute__((noinline)) lanot_err_t write_line_pixels(int gpio, const uint8_t* data, size_t length) {
  Line line(gpio);
  return write_pixels(line, data, length);
}

}  // namespace

// Open drain with a pull-up, and let go. Only configured the first time.
lanot_err_t Esp8266Hal::claim_open_drain(int gpio, PinUse use) {
  if (gpio == kRtcPin) return LANOT_ERR_INVALID_ARG;  // it has neither
  const bool configured = used_for(gpio, use);
  const lanot_err_t error = claim(gpio, use);
  if (error != LANOT_OK || configured) return error;
  write_pins(1u << gpio, true);
  gpio_config_t config = {};
  config.pin_bit_mask = 1u << gpio;
  config.mode = GPIO_MODE_OUTPUT_OD;  // the input always works on this chip
  // Too weak for a bus in use, but it lets a bus with nothing on it answer "no device"
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  return gpio_config(&config);
}

// --- I2C ---

lanot_err_t Esp8266Hal::i2c_open(int bus, int sda, int scl) {
  if (bus < 0 || bus >= kMaxI2cBuses || sda == scl) return LANOT_ERR_INVALID_ARG;
  I2cBus& entry = i2c_[bus];
  if (entry.open) return entry.sda == sda && entry.scl == scl ? LANOT_OK : LANOT_ERR_INVALID_STATE;
  lanot_err_t error = claim_open_drain(sda, PinUse::kI2c);
  if (error == LANOT_OK) error = claim_open_drain(scl, PinUse::kI2c);
  if (error != LANOT_OK) return error;
  entry = {true, static_cast<int8_t>(sda), static_cast<int8_t>(scl)};
  return LANOT_OK;
}

lanot_err_t Esp8266Hal::i2c_probe(int bus, uint8_t address, uint32_t timeout_ms) {
  if (bus < 0 || bus >= kMaxI2cBuses) return LANOT_ERR_INVALID_STATE;
  return i2c_transfer({static_cast<uint8_t>(bus), address, kProbeHz}, nullptr, 0, nullptr, 0, timeout_ms);
}

lanot_err_t Esp8266Hal::i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                                     size_t in_length, uint32_t timeout_ms) {
  if (device.bus >= kMaxI2cBuses || !i2c_[device.bus].open) return LANOT_ERR_INVALID_STATE;
  I2cPins pins(i2c_[device.bus].sda, i2c_[device.bus].scl);
  SoftI2c<I2cPins> master(pins, device.hz, timeout_ms);
  return master.transfer(device.address, out, out_length, in, in_length);
}

// --- 1-Wire ---

lanot_err_t Esp8266Hal::onewire_open(int gpio) { return claim_open_drain(gpio, PinUse::kOnewire); }

lanot_err_t Esp8266Hal::onewire_reset(int gpio, bool* present) {
  *present = false;
  if (!used_for(gpio, PinUse::kOnewire)) return LANOT_ERR_INVALID_STATE;
  if (!read_pins(1u << gpio)) return LANOT_ERR_TIMEOUT;  // held low, or no pull-up
  *present = reset_line(gpio);
  return LANOT_OK;
}

lanot_err_t Esp8266Hal::onewire_write_bit(int gpio, bool bit) {
  if (!used_for(gpio, PinUse::kOnewire)) return LANOT_ERR_INVALID_STATE;
  write_line(gpio, bit);
  return LANOT_OK;
}

lanot_err_t Esp8266Hal::onewire_read_bit(int gpio, bool* bit) {
  if (!used_for(gpio, PinUse::kOnewire)) return LANOT_ERR_INVALID_STATE;
  *bit = read_line(gpio);
  return LANOT_OK;
}

// --- Pulses and pixels ---

lanot_err_t Esp8266Hal::pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) {
  *count = 0;
  const lanot_err_t error = claim_open_drain(gpio, PinUse::kPulse);
  if (error != LANOT_OK) return error;
  write_pins(1u << gpio, false);
  delay_ms(low_ms);
  // Interrupts have 50 us at a time in there. A task that they wake up would take longer, so it has to wait.
  vTaskSuspendAll();
  const lanot_err_t result = read_line_pulses(gpio, lengths, capacity, count);
  xTaskResumeAll();
  return result;
}

lanot_err_t Esp8266Hal::pixels_write(int gpio, const uint8_t* data, size_t length) {
  if (length == 0 || gpio == kRtcPin) return LANOT_ERR_INVALID_ARG;
  const bool configured = used_for(gpio, PinUse::kPixels);
  lanot_err_t error = claim(gpio, PinUse::kPixels);
  if (error != LANOT_OK) return error;
  if (!configured) {
    write_pins(1u << gpio, false);
    gpio_config_t config = {};
    config.pin_bit_mask = 1u << gpio;
    config.mode = GPIO_MODE_OUTPUT;
    config.intr_type = GPIO_INTR_DISABLE;
    error = gpio_config(&config);
    if (error != LANOT_OK) return error;
    ets_delay_us(kPixelLatchUs);  // what the LEDs saw before this was not data
  }
  vTaskSuspendAll();
  error = write_line_pixels(gpio, data, length);
  xTaskResumeAll();
  return error;
}

}  // namespace prometheus
